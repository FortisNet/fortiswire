// Linux only, included inside the supervisor's private namespace.
// Files live on the persistent state volume. Only the SSH administrator
// process writes them. The unprivileged packet worker only reads public pins.
namespace registry {
bool managed = false;
std::vector<unsigned char> admission_key, access_key;
std::array<std::string, capacity::ceiling> loaded;
constexpr char directory[] = "/var/lib/fortis/fortiswire";

bool digest(std::string_view id) {
  return id.size() == 64 && id.find_first_not_of("0123456789abcdef") == id.npos;
}

std::string fingerprint(const X509* cert) {
  unsigned char bytes[32];
  unsigned size = 0;
  require(X509_digest(cert, EVP_sha256(), bytes, &size) && size == sizeof(bytes), "certificate digest");
  std::string out;
  for (auto byte : bytes) {
    constexpr char hex[] = "0123456789abcdef";
    out += hex[byte >> 4];
    out += hex[byte & 15];
  }
  return out;
}

std::string read_file(const std::string& name, bool optional = false) {
  int fd = open(name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (optional && fd < 0 && errno == ENOENT) return {};
  File file(fd);
  struct stat st{};
  require(!fstat(fd, &st) && S_ISREG(st.st_mode) && !st.st_uid && !(st.st_mode & 0022) &&
          st.st_size > 0 && st.st_size <= ((name=="leases" || name.starts_with("leases.")) ? 20000 : (name=="authority.bundle" || name=="authority-root.pub") ? 10000 : 4096), "unsafe gateway file");
  std::string data(st.st_size, 0);
  require(read(fd, data.data(), data.size()) == st.st_size && data.find('\0') == data.npos, "gateway read");
  return data;
}

std::string slot_file(unsigned index) { return "slot-" + std::to_string(index + 1); }

bool denied(const std::string& id) {
  struct stat st{};
  return lstat(("deny-" + id).c_str(), &st) == 0 || errno != ENOENT;
}

std::string active(unsigned index) {
  auto id = read_file(slot_file(index), true);
  if (id.empty()) return {};
  require(digest(id), "invalid slot digest");
  return denied(id) ? std::string{} : id;
}

void publish(int dir, const std::string& name, std::string_view value) {
  // Writers hold the directory lock. Publish the file only after its data is durable.
  const char* tmp = ".pending";
  require(!unlink(tmp) || errno == ENOENT, "pending update");
  File file(open(tmp, O_WRONLY | O_CREAT | O_CLOEXEC | O_EXCL, 0600));
  require(write(file.fd, value.data(), value.size()) == ssize_t(value.size()) &&
          !fchmod(file.fd, 0644) && !fsync(file.fd) &&
          !rename(tmp, name.c_str()) && !fsync(dir), "persist gateway update");
}

void enter_registry() {
  require(geteuid() == 0 && chdir(directory) == 0, "gateway state unavailable");
  struct stat st{};
  require(!lstat(directory, &st) && S_ISDIR(st.st_mode) && !st.st_uid &&
          (st.st_mode & 0777) == 0711, "gateway state permissions");
}

std::string trust_root() {
  auto root = read_file("authority-root.pub",true);
  if (!root.empty()) {
    if (root.back()=='\n') root.pop_back();
    require(digest(root) || (root.size()==5293 && root[64]=='\n' && digest(root.substr(0,64))),"invalid authority root");
  }
  return root;
}

int update_authority() {
  enter_registry();
  alarm(10);
  std::string wire;
  for (char c; std::cin.get(c);) {
    require(wire.size()<10000 && c, "authority length");
    wire+=c;
  }
  require(std::cin.eof(), "authority input");
  File dir(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  require(!flock(dir.fd,LOCK_EX), "authority lock");
  const auto root = trust_root();
  auto next = fortis::auth::VerifyAuthorityBundle(wire,root);
  require(next && next->current(std::time(nullptr)), "invalid authority");
  auto previous = read_file("authority.bundle",true);
  if (wire == previous) return 0;
  if (!previous.empty()) {
    auto prior = fortis::auth::VerifyAuthorityBundle(previous,root);
    // During a v1 -> v2 pin upgrade, use the old Ed25519 statement only
    // as a revision floor. The incoming and active bundles need both signatures.
    if (!prior && root.size()==5293 && previous.size()<=512)
      prior = fortis::auth::AuthenticateAuthority(previous,root.substr(0,64));
    require(prior && prior->revision < next->revision, "authority rollback");
  }
  publish(dir.fd,"authority.bundle",wire);
  return 0;
}

std::optional<fortis::auth::Authority> authority;
std::string active_bundle;
std::string lease_file = "leases";

void check_authority() {
  if (authority) require(authority->current(std::time(nullptr)) &&
    read_file("authority.bundle")==active_bundle, "restart for authority update");
}

#include "paid_leases.hpp"

std::vector<std::string> config() {
  enter_registry();
  std::istringstream in(read_file("gateway.conf"));
  std::vector<std::string> args;
  for (std::string token; in >> token;) args.push_back(token);
  admission_key.clear();
  access_key.clear();
  if (!args.empty() && args[0] == "token-exit") {
    const auto anchor = trust_root();
    active_bundle = read_file("authority.bundle",true);
    if (!anchor.empty() || !active_bundle.empty()) {
      authority = fortis::auth::VerifyAuthorityBundle(active_bundle,anchor);
      require(authority && authority->current(std::time(nullptr)), "authority required");
      lease_file = "leases." + std::to_string(authority->revision);
    }
    auto pin = authority ? "dual-v1 "+authority->admission : read_file("admission.pub");
    if (pin.back() == '\n') pin.pop_back();
    const bool dual = pin.starts_with("dual-v1 ");
    if (dual) pin.erase(0,8);
    require(digest(pin), "invalid admission key");
    auto nibble = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
    for (size_t i = 0; i < pin.size(); i += 2)
      admission_key.push_back(nibble(pin[i])*16 + nibble(pin[i+1]));
    if (dual) {
      auto root = authority ? "fortisauth-v1 "+authority->grant : read_file("lease.pub");
      if (root.back()=='\n') root.pop_back();
      require(root.starts_with("fortisauth-v1 "), "signed checkpoints required");
      root.erase(0,14);
      require(digest(root) && root!=pin, "distinct access key required");
      for (size_t i=0; i<root.size(); i+=2)
        access_key.push_back(nibble(root[i])*16 + nibble(root[i+1]));
    }
    args[0] = "paid-exit";
  }
  product_pool = !access_key.empty() && !read_file("product-ca.pem",true).empty();
  // Root-owned opt-in. Existing 32-listener profiles remain unchanged.
  dedicated_slots = reserved_profile(read_file("dedicated-slots.v1",true));
  const auto channels = read_file("app-channels.v1",true);
  if (!channels.empty()) {
    unsigned n{};
    auto parsed=std::from_chars(channels.data(),channels.data()+channels.size(),n);
    require(product_pool && args.size()==34 && args[0]=="paid-exit" &&
            parsed.ec==std::errc{} && channels==std::to_string(n)+"\n" &&
            capacity::automatic(n), "invalid app channel profile");
    app_channels=n;
  }
  require(args.size() >= 3 && args.size() <= max_devices + 2 &&
          (args[0] == "private" || args[0] == "exit" || args[0] == "paid-exit" || args[0] == "paid-private"), "gateway configuration");
  paid = args[0] == "paid-exit" || args[0] == "paid-private";
  if (paid) args[0].erase(0, 5);
  audience = args[1];
  auto local = address(args[1].c_str(), "41202");
  for (size_t i = 2; i < args.size(); ++i)
    PeerSources::parse(args[i], local.sin_addr);
  return args;
}

void validate_client(X509* cert) {
  std::unique_ptr<X509_STORE, decltype(&X509_STORE_free)> ca(X509_STORE_new(), X509_STORE_free);
  std::unique_ptr<X509_STORE_CTX, decltype(&X509_STORE_CTX_free)> ctx(X509_STORE_CTX_new(), X509_STORE_CTX_free);
  require(ca && ctx && X509_STORE_load_locations(ca.get(), "ca.pem", nullptr) == 1 &&
          X509_STORE_CTX_init(ctx.get(), ca.get(), cert, nullptr) == 1 &&
          X509_STORE_CTX_set_purpose(ctx.get(), X509_PURPOSE_SSL_CLIENT) == 1 &&
          X509_verify_cert(ctx.get()) == 1 && !X509_check_ca(cert) &&
          X509_check_host(cert, "client.test", 0, X509_CHECK_FLAG_NO_WILDCARDS |
                          X509_CHECK_FLAG_NEVER_CHECK_SUBJECT, nullptr) == 1, "untrusted client");
}

int manage() {
  const auto count = config().size() - 2;
  alarm(10);
  std::string request;
  for (char byte; std::cin.get(byte);) {
    require(request.size() < 8192 && byte, "request limit");
    request += byte;
  }
  require(std::cin.eof(), "incomplete request");
  auto end = request.find('\n');
  require(end < 80, "command line");
  std::istringstream line(request.substr(0, end));
  std::string verb, number, id, extra;
  require((line >> verb >> number >> id) && !(line >> extra) && digest(id), "gateway command");
  auto index = integer(number, count) - 1;
  auto pem = request.substr(end + 1);
  File dir(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  require(!flock(dir.fd, LOCK_EX), "registry lock");
  if (verb == "revoke") {
    require(pem.empty(), "unexpected body");
    // A late retry must never affect a replacement. A tombstone also
    // prevents a delayed grant arriving after an uncertain network result.
    for (unsigned i = 0; i < max_devices; ++i)
      require(i == index || read_file(slot_file(i), true) != id, "wrong device slot");
    publish(dir.fd, "deny-" + id, "revoked\n");
  } else {
    require(verb == "grant" && !denied(id), "invalid or retired grant");
    if (product_pool && index>=3 && index<31) {
      auto checkpoint = read_file(lease_file,true);
      require(checkpoint.empty() || !parse_leases(checkpoint).coordinated,"reserved app route");
    }
    auto old = active(index);
    require(old.empty() || old == id, "occupied slot");
    for (unsigned i = 0; i < max_devices; ++i)
      require(i == index || active(i) != id, "duplicate pin");
    std::unique_ptr<BIO, decltype(&BIO_free)> input(BIO_new_mem_buf(pem.data(), int(pem.size())), BIO_free);
    require(bool(input), "certificate input");
    std::unique_ptr<X509, decltype(&X509_free)> cert(PEM_read_bio_X509(input.get(), nullptr, nullptr, nullptr), X509_free);
    require(cert && fingerprint(cert.get()) == id, "invalid certificate");
    validate_client(cert.get());
    std::unique_ptr<BIO, decltype(&BIO_free)> output(BIO_new(BIO_s_mem()), BIO_free);
    require(output && PEM_write_bio_X509(output.get(), cert.get()) == 1, "certificate encoding");
    char* data{};
    auto size = BIO_get_mem_data(output.get(), &data);
    require(size > 0, "empty certificate");
    publish(dir.fd, "pin-" + id + ".pem", std::string_view(data, size));
    publish(dir.fd, slot_file(index), id);
  }
  std::cout << "ok " << verb << " " << index + 1 << " " << id << std::endl;
  return 0;
}
}  // namespace registry
