// Minimal exit-client launcher for a disposable guest without Python. It does
// what point/agent.py does for one connection: open a TUN device, start
// fortis-link on it, grant after the gateway's offer, give the device the
// leased address and a default route, then hold the tunnel until killed.
// Lab only. It changes routes in whatever network namespace it runs in, so
// run it only inside a throwaway namespace.
//
//   lab_client FORTIS_LINK LOCAL_IP LOCAL_PORT GATEWAY_IP GATEWAY_PORT [DEVICE]
//
// With a DEVICE name no default route is installed, so several clients can
// share one namespace. Their load tools then bind to their own device.
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static void fail(const char* what) {
  std::perror(what);
  std::exit(1);
}
static char expect(int fd, int ms) {
  pollfd p{fd, POLLIN, 0};
  char c = 0;
  if (poll(&p, 1, ms) != 1 || read(fd, &c, 1) != 1) fail("link setup");
  return c;
}

int main(int argc, char** argv) {
  if ((argc != 6 && argc != 7) || !std::getenv("FORTIS_DISPOSABLE_LAB")) return 2;
  const char* device = argc == 7 ? argv[6] : "fwclient0";
  const bool route = argc == 6;
  const int tun = open("/dev/net/tun", O_RDWR | O_NONBLOCK);
  ifreq req{};
  std::strncpy(req.ifr_name, device, IFNAMSIZ - 1);
  req.ifr_flags = IFF_TUN | IFF_NO_PI;
  if (tun < 0 || ioctl(tun, TUNSETIFF, &req)) fail("tun");
  const auto begun = std::chrono::steady_clock::now();
  auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count(); };
  int to_worker[2], from_worker[2];
  if (pipe(to_worker) || pipe(from_worker)) fail("pipe");
  const pid_t pid = fork();
  if (pid < 0) fail("fork");
  if (!pid) {
    dup2(to_worker[0], 0);
    dup2(from_worker[1], 1);
    close(to_worker[1]);
    close(from_worker[0]);
    const std::string fd = std::to_string(tun);
    execl(argv[1], "fortis-link", "exit-client", argv[2], argv[3], argv[4], argv[5], fd.c_str(), nullptr);
    _exit(127);
  }
  close(to_worker[0]);
  close(from_worker[1]);
  if (expect(from_worker[0], 13000) != 'P') fail("offer");
  const double offered = ms();  // handshake, key installation and the gateway's first control
  const int slot = expect(from_worker[0], 1000);
  if (slot < 1 || slot > 32) fail("slot");
  // The lease: 192.0.2.1 for slot 1, otherwise 192.0.2.(slot + 1). Peer is 192.0.2.2.
  const std::string local = "192.0.2." + std::to_string(slot == 1 ? 1 : slot + 1);
  const std::string commands =
      "ip addr add " + local + " peer 192.0.2.2 dev " + device + " && ip link set " + device +
      " mtu 1420 up" + (route ? std::string(" && ip route replace default dev ") + device : std::string());
  if (std::system(commands.c_str())) fail("configure");
  if (write(to_worker[1], "G", 1) != 1) fail("grant");
  if (expect(from_worker[0], 6000) != 'R') fail("ready");
  std::printf("LAB-CLIENT-READY %s %s offer_ms=%.1f ready_ms=%.1f\n", device, local.c_str(), offered, ms());
  std::fflush(stdout);
  int status = 0;
  waitpid(pid, &status, 0);
  std::printf("LAB-CLIENT-ENDED %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}
