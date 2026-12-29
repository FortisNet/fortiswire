// asuser UID COMMAND... : run a command as another user, for the firewall check.
#include <cstdlib>
#include <grp.h>
#include <unistd.h>
int main(int n, char** v) {
  const auto id = unsigned(std::atoi(v[1]));
  if (n < 3 || setgroups(0, nullptr) || setgid(id) || setuid(id)) return 2;
  execv(v[2], v + 2);
  return 3;
}
