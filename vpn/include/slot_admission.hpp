#pragma once
// Included after gateway_registry.hpp, in the same namespace.
// Operator-owned credential directory. A marker of any type (even a
// dangling symlink) denies the slot. Unexpected lookup errors fail closed.
bool admitted(unsigned index) {
  if (registry::managed) {
    if (registry::direct(index)) return registry::product_fresh(std::time(nullptr));
    auto id = registry::active(index);
    return !id.empty() && registry::permitted(index,id) && (registry::loaded[index].empty() || registry::loaded[index] == id);
  }
  struct stat info{};
  auto marker = "revoked-" + std::to_string(index + 1);
  return lstat(marker.c_str(), &info) < 0 && errno == ENOENT;
}
