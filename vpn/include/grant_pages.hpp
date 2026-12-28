#pragma once

// Keep the existing service-token verifier and its 4096-byte wire bound.
// Each page authenticates its position AND a digest of the entire checkpoint.
// Nothing becomes eligible until every page and the assembled body verify.
namespace grant_pages {
constexpr size_t chunk = 2304;
constexpr size_t max_pages = 8;
constexpr size_t wire_limit = max_pages * 4097;
inline std::string digest(const std::string& body) {
  unsigned char bytes[32];
  unsigned n{};
  require(EVP_Digest(body.data(), body.size(), bytes, &n, EVP_sha256(), nullptr) == 1 && n == sizeof bytes,
          "checkpoint digest");
  std::string out;
  for (auto byte : bytes) {
    constexpr char hex[] = "0123456789abcdef";
    out += hex[byte >> 4];
    out += hex[byte & 15];
  }
  return out;
}

template<class Verify>
std::string assemble(const std::string& wire, Verify verify) {
  require(wire.starts_with("FWP1\n") && wire.size() <= wire_limit, "checkpoint framing");
  std::string_view rest(wire);
  rest.remove_prefix(5);
  std::string body, hash;
  unsigned count = 0;
  for (unsigned i=0; ; ++i) {
    const auto end = rest.find('\n');
    require(i < max_pages && end != 0, "checkpoint page count");
    const auto page = verify(rest.substr(0,end));
    const auto newline = page.find('\n');
    require(newline != page.npos, "missing page header");
    if (!i) {
      std::istringstream fields(page.substr(0,newline));
      std::string tag;
      unsigned index{};
      require((fields >> tag >> index >> count >> hash) && count && count <= max_pages &&
              hash.size()==64, "invalid page header");
    }
    require(page.substr(0,newline) == "FWP1 " + std::to_string(i) + " " +
            std::to_string(count) + " " + hash, "checkpoint page mismatch");
    const auto length = page.size()-newline-1;
    const bool last = i+1 == count;
    require(last == (end == rest.npos) && length && length <= chunk && (last || length == chunk),
            "incomplete checkpoint");
    body.append(page,newline+1,length);
    if (last) break;
    rest.remove_prefix(end+1);
  }
  require(digest(body)==hash, "checkpoint mismatch");
  return body;
}
}
