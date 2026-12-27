#pragma once
#include "capacity_policy.hpp"
#include "fortisauth_authority.hpp"
// Run the real checkpoint parser without a network configuration.
#include "point_worker.hpp"
#include "local_routes.hpp"
#include "device_admission.hpp"
#include <iostream>
#include <vector>
#include <sstream>
#include <ctime>
#include <sys/file.h>
#include <sys/stat.h>
#include <openssl/x509v3.h>

using namespace vpn::point;
struct File {
  int fd;
  explicit File(int descriptor) : fd(descriptor) { require(fd >= 0, "descriptor"); }
  ~File() { close(fd); }
};
struct PeerSources {
  static void parse(std::string_view, in_addr) { throw std::logic_error("no network in fixture"); }
};
#include "gateway_registry.hpp"
