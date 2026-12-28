#include "point_worker.hpp"

namespace {
using namespace vpn::point;
void run(bool server, const sockaddr_in& local, const sockaddr_in& remote, int packets, bool pooled, bool internet, bool ticketed) {
  restrict_worker(packets);
  require(local.sin_addr.s_addr != remote.sin_addr.s_addr || local.sin_port != remote.sin_port, "same endpoint");
  Socket sock;
  require(bind(sock.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0 &&
              connect(sock.fd(), reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0, "endpoint");
  Supervisor supervisor{};
  if (const auto* df = std::getenv("FW_OUTER_DF")) supervisor.outer_df = std::strcmp(df, "off") != 0;
  // Lab comparison only: FW_AGGREGATE=4 lets waiting packets share a record. The gateway must have it too.
  if (const auto* share = std::getenv("FW_AGGREGATE")) {
    const int wanted = std::atoi(share);
    supervisor.aggregate = wanted >= 2 && wanted <= int(aggregate_limit) ? unsigned(wanted) : 0;
  }
  // Lab comparison only: FW_SOCKET_BATCH=4 turns socket batching on.
  if (const auto* batch = std::getenv("FW_SOCKET_BATCH")) supervisor.socket_batch = unsigned(std::atoi(batch));
  if (const auto* segment = std::getenv("FW_SOCKET_GSO")) supervisor.socket_segment = !std::strcmp(segment, "yes");
  // Lab comparison only: FW_SEND_PRESSURE=fail restores the old rule.
  if (const auto* pressure = std::getenv("FW_SEND_PRESSURE"))
    supervisor.send_pressure = std::strcmp(pressure, "fail") != 0;
  std::string ticket;
  if (ticketed) {
    // One bounded line over the supervisor socket before normal P/G/R controls.
    // Never accept a ticket in argv or the environment.
    const auto deadline = Time::now() + std::chrono::seconds(2);
    std::array<char, 769> buffer{};
    while (ticket.empty() || ticket.back() != '\n') {
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Time::now()).count();
      pollfd fd{supervisor.input, POLLIN, 0};
      require(ms > 0 && poll(&fd, 1, static_cast<int>(ms)) > 0, "ticket deadline");
      auto n = read(fd.fd, buffer.data(), buffer.size() - ticket.size());
      require(n > 0, "missing ticket");
      ticket.append(buffer.data(), static_cast<size_t>(n));
      require(ticket.size() <= 768 || ticket.back() == '\n', "oversize ticket");
    }
    ticket.pop_back();
    require(!ticket.empty() && ticket.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") == ticket.npos,
        "invalid ticket");
    supervisor.admission = ticket;
    // The long outage qualification uses the same adaptive negotiation
    // as mobile. A standard ticket retains the four-minute session bound.
    supervisor.mobile = vpn::lab::adaptive::expiry(ticket) > 0;
  }
  transfer(server, sock, packets, pooled, 0, nullptr, internet, supervisor);
}
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGPIPE, SIG_IGN);
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--cipher-info") return vpn::lab::print_cipher_info();
    const bool ticketed = argc == 7 && !std::strcmp(argv[1], "ticket-client");
    const bool internet = ticketed || (argc == 7 && !std::strcmp(argv[1], "exit-client"));
    const bool pooled = internet || (argc == 7 && !std::strcmp(argv[1], "pool-client"));
    require(argc == 7 && (pooled || !std::strcmp(argv[1], "client") || !std::strcmp(argv[1], "server")), "role and endpoints");
    run(std::string_view(argv[1]) == "server", address(argv[2], argv[3]), address(argv[4], argv[5]),
        integer(argv[6], 1048575), pooled, internet, ticketed);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FortisWire link stopped (%s)\n", error.what());
    return 1;
  }
}
