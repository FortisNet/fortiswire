// Included after GatewaySlot. Only coordinated gateways use a single product
// dispatcher. Its copy of the lease snapshot is the authority for the class.
// No addresses, proof IDs or lookup handles cross this diagnostics channel.
struct SessionCounts {
  long long observed{std::time(nullptr)};
  SessionEvents totals{};
  std::array<unsigned long long,25> transport{};
  long long minimum_left{-1};
  PolicyOutcomes drops{};
  long long lag{-1};
  long long worker{},cpu{-1},peak_kib{-1},handshake_ms{-1};
  unsigned paid{},free{},dedicated{},unknown{},pending{};
  bool bounded(unsigned n) const {
    return paid<=n && free<=n && dedicated<=n && unknown<=n && pending<=n &&
           paid+free+dedicated+unknown<=n;
  }
  void observe(const GatewaySlot& slot) {
    if (slot.candidate) ++pending;
    if (!slot.current) return;
    auto remaining = static_cast<long long>(slot.current->ep.writes_left());
    if (minimum_left < 0 || minimum_left > remaining) minimum_left = remaining;
    if (!slot.current->product) { ++dedicated; return; }
    auto tier=registry::leases.tier(slot.current->admission.product_id);
    if (tier=='p') ++paid;
    else if (tier=='f') ++free;
    else ++unknown;
  }
};

// Loss is preferable to blocking the packet loop. The parent owns the
// root-only registry and accepts only a fixed-size, bounded gauge message.
struct SessionReporter {
  int sockets[2]{-1,-1};
  void start() {
    if (registry::managed && registry::product_pool)
      (void)socketpair(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,sockets);
  }
  ~SessionReporter() { for (auto fd:sockets) if (fd>=0) close(fd); }
  void sample(const std::vector<GatewaySlot>& slots) const {
    if (sockets[1]<0) return;
    SessionCounts counts;
    counts.totals=events;
    counts.transport=transport_metrics.snapshot();
    counts.drops=outcomes;
    if (registry::leases.issued>0 && registry::leases.issued<=counts.observed)
      counts.lag=counts.observed-registry::leases.issued;
    counts.worker=getpid();
    struct rusage usage{};
    if (!getrusage(RUSAGE_SELF,&usage)) counts.peak_kib=usage.ru_maxrss;
    static SessionEvents baseline{};
    if (events.handshakes>baseline.handshakes)
      counts.handshake_ms=(events.elapsed_ms-baseline.elapsed_ms)/(events.handshakes-baseline.handshakes);
    baseline=events;
    // CPU percentage of one core. Use elapsed time, not a nominal tick.
    static auto previous=Time::now();
    static auto ticks=std::clock();
    const auto now=Time::now();
    const auto current=std::clock();
    const auto seconds=std::chrono::duration<double>(now-previous).count();
    if (ticks>=0 && current>=ticks && seconds>=1 && seconds<20)
      counts.cpu=std::clamp<long long>(static_cast<long long>(
        100.0*(current-ticks)/(CLOCKS_PER_SEC*seconds)+0.5),0,100);
    previous=now;
    ticks=current;
    for (size_t i=0;i<slots.size();++i) if (i!=31) counts.observe(slots[i]);
    (void)send(sockets[1],&counts,sizeof(counts),MSG_DONTWAIT|MSG_NOSIGNAL);
  }
  void publish(unsigned n) const {
    SessionCounts c{};
    if (sockets[0]<0 || recv(sockets[0],&c,sizeof(c),MSG_TRUNC|MSG_DONTWAIT)!=sizeof(c) || !c.bounded(n)) return;
    const auto now=std::time(nullptr);
    if (c.observed<=now-15 || c.observed>now) return;
    // Keep the legacy file byte-for-byte compatible. Telemetry failures
    // must never block admission, change lease state or stop forwarding.
    if (c.minimum_left >= -1 && c.minimum_left <= 1048576) {
      char line[768];
      int pos=std::snprintf(line,sizeof(line),"%lld %lld %lld",c.observed,c.worker,c.minimum_left);
      for (auto counter:c.transport) {
        if (pos<=0 || size_t(pos)>=sizeof(line)) break;
        int added=std::snprintf(line+pos,sizeof(line)-pos," %llu",counter);
        if (added<0) { pos=-1; break; }
        pos+=added;
      }
      if (pos>0 && size_t(pos)<sizeof(line)) {
        line[pos++]='\n';
        constexpr auto temp=".transport-counts.tmp";
        (void)unlink(temp);
        int output=open(temp,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
        if (output>=0) {
          bool complete=write(output,line,size_t(pos))==pos;
          close(output);
          if (!complete || rename(temp,"transport-counts.v1")) (void)unlink(temp);
        }
      }
    }
    // Do not use the signed registry writer or its lock for transient stats.
    char data[640];
    const auto& e=c.totals;
    int len=std::snprintf(data,sizeof(data),"%lld %u %u %u %u %u %lld %lld %llu %llu %llu %llu %llu %lld %llu %lld "
       "%lld %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
       c.observed,c.paid,c.free,c.dedicated,c.unknown,c.pending,
       c.worker,c.cpu,e.opened,e.replaced,e.retired,e.adapter_failures,e.io_failures,
       c.peak_kib,e.handshake_failures,c.handshake_ms,c.lag,c.drops.inbound,c.drops.outbound,
       c.drops.oversize,e.revoked,e.closed,e.durations[0],e.durations[1],e.durations[2],
       e.durations[3],e.durations[4],e.durations[5]);
    if (len<=0 || size_t(len)>=sizeof(data)) return;
    const auto tmp=".session-counts.tmp";
    (void)unlink(tmp);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    if (fd<0) return;
    const bool ok=write(fd,data,size_t(len))==len;
    close(fd);
    if (!ok || rename(tmp,"session-counts.v1")!=0) (void)unlink(tmp);
  }
};
SessionReporter session_reporter;
