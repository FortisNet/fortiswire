// Included in the Linux supervisor's private namespace. A slot is an open
// server TUN, not a UDP port, a pin, a handshake or a billing entitlement.
namespace gateway_capacity {
constexpr char policy_file[] = "capacity.v1";
constexpr char owner_file[] = ".capacity-owner";
using vpn::point::capacity::Profile;
using vpn::point::capacity::Policy;
using vpn::point::capacity::monitor;
Profile profile(unsigned count) {
  return {count, count >= monitor && !registry::access_key.empty()};
}
Policy read_policy(Profile p) {
  return vpn::point::capacity::parse(p, registry::read_file(policy_file, true));
}

struct Usage {
  unsigned clients{};
  bool monitoring{};
};
Usage usage(Profile p) {
  // Count every worker, including adapters in transit to a worker. The
  // kernel removes a nonpersistent TUN when its last descriptor closes.
  std::unique_ptr<struct if_nameindex, decltype(&if_freenameindex)> names(if_nameindex(), if_freenameindex);
  require(names != nullptr, "cannot count VPN interfaces");
  Usage used;
  for (auto* i = names.get(); i->if_index; ++i) {
    std::string_view name(i->if_name);
    if (!name.starts_with("fwpoint")) continue;
    name.remove_prefix(7);
    unsigned index{};
    auto end = name.data() + name.size();
    auto parsed = std::from_chars(name.data(), end, index);
    if (parsed.ec != std::errc{} || parsed.ptr != end || index >= p.provisioned ||
        (name.size() > 1 && name.front() == '0')) continue;
    if (p.is_monitor(index + 1)) used.monitoring = true;
    else ++used.clients;
  }
  return used;
}

struct Lock {
  File directory{open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  explicit Lock(int mode) { require(!flock(directory.fd, mode), "capacity lock"); }
};

// Only the parent holds this lock. A crash, stop or old binary must not
// leave a CLI that claims it changed the limit on a live gateway.
struct Owner {
  File file{open(owner_file, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600)};
  explicit Owner(Profile p) {
    Lock lock(LOCK_EX);
    struct stat st{};
    auto data = p.encode();
    require(!fstat(file.fd, &st) && S_ISREG(st.st_mode) && !st.st_uid && !(st.st_mode & 0077) &&
            st.st_nlink == 1 && !flock(file.fd, LOCK_EX | LOCK_NB) && !ftruncate(file.fd, 0) &&
            write(file.fd, data.data(), data.size()) == ssize_t(data.size()), "gateway ownership");
  }
};

Profile running() {
  File owner(open(owner_file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
  require(flock(owner.fd, LOCK_SH | LOCK_NB) == -1 && errno == EWOULDBLOCK, "gateway offline");
  auto raw = registry::read_file(owner_file);
  std::istringstream in(raw);
  Profile p{};
  require((in >> p.provisioned >> p.reserved) && p.provisioned && p.provisioned <= (p.reserved ? vpn::point::capacity::ceiling : unsigned(max_devices)) &&
          (!p.reserved || p.provisioned >= monitor) && p.encode() == raw, "gateway profile");
  return p;
}

// Caller holds the directory lock until descriptor transfer. No lookup on
// the forwarding path. Never apply the target to an already opened TUN.
void admit(Profile p, unsigned slot) {
  if (p.is_monitor(slot)) return;  // still subject to normal authorization
  auto policy = read_policy(p);
  const auto target = capacity::constrained(policy.target(p), capacity::current_pressure());
  require(usage(p).clients < target, "gateway at capacity");
}

int command(int argc, char** argv) {
  registry::enter_registry();
  const std::string_view op = argc ? argv[0] : "status";
  const bool set = argc == 3 && op == "slots" && std::string_view(argv[1]) == "set";
  // Separate from manual "slots set". An observer may have sampled the
  // gateway before an operator lowered its ceiling or began a drain.
  const bool resize = argc == 4 && op == "resize";
  const bool change = set || resize || op == "drain" || op == "resume";
  require(set || resize || (argc <= 1 && (change || op == "status" || op == "stats" || op == "slots" || op == "available")),
          "usage: fortis vpn status | stats | slots | slots set N | drain | resume");
  Lock lock(change ? LOCK_EX : LOCK_SH);
  auto p = running();
  auto policy = read_policy(p);
  const auto before = policy;
  if (resize) {
    // Compare and publish under the same lock used by manual changes.
    // No implicit resume, arbitrary jumps or replays, even after A→B→A.
    require(!before.drain && std::to_string(before.revision) == argv[1] &&
            std::to_string(before.limit) == argv[2], "stale capacity observation");
    const std::string_view target = argv[3];
    const auto parsed = std::from_chars(target.data(), target.data() + target.size(), policy.limit);
    require(parsed.ec == std::errc{} && std::to_string(policy.limit) == target &&
            vpn::point::capacity::automatic(policy.limit), "invalid capacity step");
    require(vpn::point::capacity::automatic(before.limit) && policy.limit <= p.provisioned &&
            (policy.limit + 16 == before.limit || before.limit + 16 == policy.limit),
            "unavailable capacity step");
  } else if (set) {
    std::string_view arg(argv[2]);
    auto end = arg.data() + arg.size();
    auto result = std::from_chars(arg.data(), end, policy.limit);
    require(result.ec == std::errc{} && result.ptr == end && arg.front() != '0' &&
            policy.limit <= p.provisioned, "expected a positive slot count within provisioned capacity");
  } else if (change) {
    policy.drain = op == "drain";
  }
  const auto pressure = capacity::current_pressure();
  if (resize && policy.limit > before.limit)
    require(pressure == capacity::Pressure::normal, "automatic expansion paused by memory pressure");
  auto used = usage(p);
  if (policy.limit != before.limit || policy.drain != before.drain) {
    require(++policy.revision != 0, "capacity revision exhausted");
    registry::publish(lock.directory.fd, policy_file, policy.encode());
    syslog(LOG_NOTICE, "VPN capacity revision %llu limit %u -> %u drain %d -> %d",
           (unsigned long long)policy.revision, before.limit, policy.limit, before.drain, policy.drain);
  }
  const unsigned target = capacity::constrained(policy.target(p), pressure);
  const unsigned available = target > used.clients ? target - used.clients : 0;
  if (op == "available") {
    // Machine-readable input for the local health receipt, without a JSON parser.
    std::cout << available << '\n';
    return 0;
  }
  std::cout << std::boolalpha << "{\"provisioned\":" << p.provisioned
            << ",\"limit\":" << policy.limit << ",\"reserved\":" << unsigned(p.reserved)
            << ",\"monitorConnected\":" << used.monitoring << ",\"drain\":" << policy.drain
            << ",\"clientTarget\":" << target << ",\"connected\":" << used.clients
            << ",\"available\":" << available
            << ",\"draining\":" << (used.clients > target ? used.clients - target : 0)
            << ",\"revision\":" << policy.revision << "}\n";
  return 0;
}
}  // namespace gateway_capacity
