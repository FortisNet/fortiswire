#pragma once
// Included only by the Linux shared gateway. One secret per roaming slot,
// created after fork. No address table or authorization state in the cookie.
class RoamingCookie {
  std::array<unsigned char, 32> key_{};
#ifdef FW_NATIVE_DTLS13
  // The stateless ClientHello has a peer address but no parent listener
  // until the callback accepts it. Only the current dispatcher owns the slot.
  static inline thread_local RoamingCookie* dispatching=nullptr;
  Endpoint::Handle pending_{nullptr,SSL_free};
  int pending_fd_=-1;
  // DTLS 1.3 uses BIO_recvmmsg. A byte-read callback cannot limit a
  // batch. Only let the dispatcher consume the single inspected packet.
  static BIO* limited_socket(int fd) {
    static const auto method=[] {
      std::unique_ptr<BIO_METHOD,decltype(&BIO_meth_free)> m(
          BIO_meth_new(BIO_TYPE_FILTER|BIO_get_new_index(),"single hello"),BIO_meth_free);
      require(m && BIO_meth_set_ctrl(m.get(),[](BIO* b,int cmd,long arg,void* p){
        return BIO_ctrl(BIO_next(b),cmd,arg,p);
      }) && BIO_meth_set_recvmmsg(m.get(),[](BIO* b,BIO_MSG* msg,size_t stride,size_t count,
                                             uint64_t flags,size_t* done){
        BIO_clear_retry_flags(b);
        if (dispatching && BIO_get_data(b)) {
          BIO_set_retry_read(b);
          ERR_raise(ERR_LIB_BIO,BIO_R_NON_FATAL);
          *done=0;
          return 0;
        }
        if (dispatching) BIO_set_data(b,b);
        const int ok=BIO_recvmmsg(BIO_next(b),msg,stride,dispatching?std::min(count,size_t{1}):count,flags,done);
        BIO_copy_next_retry(b);
        return ok;
      }) && BIO_meth_set_sendmmsg(m.get(),[](BIO* b,BIO_MSG* msg,size_t stride,size_t count,
                                             uint64_t flags,size_t* done){
        BIO_clear_retry_flags(b);
        const int ok=BIO_sendmmsg(BIO_next(b),msg,stride,count,flags,done);
        BIO_copy_next_retry(b);
        return ok;
      }),"DTLS dispatch method");
      return m;
    }();
    std::unique_ptr<BIO,decltype(&BIO_free)> filter(BIO_new(method.get()),BIO_free);
    require(bool(filter),"DTLS filter");
    BIO_set_init(filter.get(),1);
    auto* socket=BIO_new_dgram(fd,BIO_NOCLOSE);
    require(socket,"DTLS socket");
    return BIO_push(filter.release(),socket);
  }
#endif
  using Tag = std::array<unsigned char, 32>;

  static uint64_t window() {
    return std::chrono::duration_cast<std::chrono::seconds>(Time::now().time_since_epoch()).count() / 10;
  }

  static bool tag(SSL* ssl, uint64_t epoch, Tag& result) {
    auto* self = static_cast<RoamingCookie*>(SSL_get_app_data(ssl));
    sockaddr_storage storage{};
#ifdef FW_NATIVE_DTLS13
    if (dispatching) {
      self=dispatching;
      std::unique_ptr<BIO_ADDR,decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(),BIO_ADDR_free);
      auto& source=reinterpret_cast<sockaddr_in&>(storage);
      size_t length=sizeof source.sin_addr;
      if (!self || !addr || !SSL_get_peer_addr(ssl,addr.get()) || BIO_ADDR_family(addr.get())!=AF_INET ||
          !BIO_ADDR_rawaddress(addr.get(),&source.sin_addr,&length) || length!=sizeof source.sin_addr) return false;
      source.sin_port=BIO_ADDR_rawport(addr.get());
      source.sin_family=AF_INET;
    } else
#endif
    if (!self || !SSL_get_rbio(ssl) || BIO_dgram_get_peer(SSL_get_rbio(ssl), &storage) <= 0 ||
        storage.ss_family != AF_INET) return false;
    auto& peer = reinterpret_cast<const sockaddr_in&>(storage);
    std::array<unsigned char, 14> input{};
    std::memcpy(input.data(), &peer.sin_addr.s_addr, 4);
    std::memcpy(input.data() + 4, &peer.sin_port, 2);
    std::memcpy(input.data() + 6, &epoch, 8);
    unsigned size = 0;
    return HMAC(EVP_sha256(), self->key_.data(), self->key_.size(), input.data(), input.size(),
                result.data(), &size) && size == result.size();
  }

  static int generate(SSL* ssl, unsigned char* out, unsigned* length) {
    Tag mac{};
    if (!tag(ssl, window(), mac)) return 0;
    std::memcpy(out, mac.data(), mac.size());
    *length = mac.size();
    return 1;
  }

  static int verify(SSL* ssl, const unsigned char* data, unsigned length) {
    Tag mac{};
    if (length != mac.size()) return 0;
    auto now = window();
    for (auto epoch : {now, now - 1})
      if (tag(ssl, epoch, mac) && !CRYPTO_memcmp(mac.data(), data, length)) return 1;
    return 0;
  }

  // DTLSv1_listen loops after sending a challenge. Yield to established
  // sessions after one datagram, even if the receive queue stays full.
  static long one_packet(BIO* bio, int op, const char*, size_t, int, long, int result, size_t*) {
    if (op == BIO_CB_READ && BIO_number_read(bio)) {
      BIO_set_retry_read(bio);
      return -1;
    }
    return result;
  }

 public:
  RoamingCookie() { require(RAND_priv_bytes(key_.data(), key_.size()) == 1, "cookie secret"); }
  ~RoamingCookie() { OPENSSL_cleanse(key_.data(), key_.size()); }

  static void configure(SSL_CTX* ctx) {
#ifdef FW_NATIVE_DTLS13
    SSL_CTX_set_stateless_cookie_generate_cb(ctx,[](SSL* s,unsigned char* data,size_t* size){
      unsigned n=0;
      int ok=generate(s,data,&n);
      *size=n;
      return ok;
    });
    SSL_CTX_set_stateless_cookie_verify_cb(ctx,[](SSL* s,const unsigned char* data,size_t size){
      return int(size==32 && verify(s,data,32));
    });
#endif
    SSL_CTX_set_cookie_generate_cb(ctx, generate);
    SSL_CTX_set_cookie_verify_cb(ctx, verify);
  }

  Endpoint::Handle listen(Socket& socket, const Credentials& keys, const sockaddr_in& local) {
    // Discard non-handshake traffic and oversized datagrams before SSL
    // allocation. This listener is the socket's only reader.
    unsigned char type{};
    std::array<unsigned char,1501> peek{};
    auto size_in = recv(socket.fd(),peek.data(),peek.size(),MSG_PEEK);
    type=peek.front();
    if (size_in < 0) return {nullptr, SSL_free};
    if (type != 22 || size_in < 67 || size_in > 1500) {
      recv(socket.fd(), &type, 1, 0);
      return {nullptr, SSL_free};
    }
#ifdef FW_NATIVE_DTLS13
    if (keys.managed()) {
      if (!pending_ || pending_fd_!=socket.fd()) {
        Endpoint::Handle listener(keys.listener(),SSL_free);
        require(listener && SSL_set_generic_value_uint(listener.get(),SSL_VALUE_DTLS_LISTENER_MAX_PENDING_CONNS,4) &&
                SSL_set_generic_value_uint(listener.get(),SSL_VALUE_DTLS_LISTENER_PENDING_TIMEOUT,10000) &&
                SSL_set_generic_value_uint(listener.get(),SSL_VALUE_DTLS_LISTENER_MAX_DGRAM_SIZE,1500),"DTLS limits");
        BIO* bio=limited_socket(socket.fd());
        require(bio,"listener BIO");
        SSL_set_bio(listener.get(),bio,bio);
        require(SSL_listen(listener.get()) && SSL_set_blocking_mode(listener.get(),0),"nonblocking listener");
        pending_=std::move(listener);
        pending_fd_=socket.fd();
      }
      BIO_set_data(SSL_get_rbio(pending_.get()),nullptr);
      require(!dispatching,"nested DTLS listener");
      dispatching=this;
      Endpoint::Handle accepted(SSL_accept_connection(pending_.get(),SSL_ACCEPT_CONNECTION_NO_BLOCK),SSL_free);
      dispatching=nullptr;

      if (!accepted) return {nullptr,SSL_free};
      pending_.reset();
      std::unique_ptr<BIO_ADDR,decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(),BIO_ADDR_free);
      sockaddr_in peer{};
      size_t n=sizeof peer.sin_addr;
      if (!addr || !SSL_get_peer_addr(accepted.get(),addr.get()) || BIO_ADDR_family(addr.get())!=AF_INET ||
          !BIO_ADDR_rawaddress(addr.get(),&peer.sin_addr,&n) || n!=sizeof peer.sin_addr ||
          peer.sin_addr.s_addr==local.sin_addr.s_addr) return {nullptr,SSL_free};
      peer.sin_family=AF_INET;
      peer.sin_port=BIO_ADDR_rawport(addr.get());
      if (!peer.sin_port || connect(socket.fd(),reinterpret_cast<sockaddr*>(&peer),sizeof peer))
        return {nullptr,SSL_free};
      return accepted;
    }
#endif
    Endpoint::Handle ssl(keys.create(), SSL_free);
    std::unique_ptr<BIO_ADDR, decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(), BIO_ADDR_free);
    require(ssl && addr && SSL_set_app_data(ssl.get(), this), "cookie listener");
    BIO* bio = BIO_new_dgram(socket.fd(), BIO_NOCLOSE);
    require(bio, "cookie BIO");
    SSL_set_bio(ssl.get(), bio, bio);
    SSL_set_accept_state(ssl.get());
    BIO_set_callback_ex(bio, one_packet);
    int status = DTLSv1_listen(ssl.get(), addr.get());
    BIO_set_callback_ex(bio, nullptr);
    if (status <= 0 || BIO_ADDR_family(addr.get()) != AF_INET) return {nullptr, SSL_free};
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = BIO_ADDR_rawport(addr.get());
    size_t size = sizeof(peer.sin_addr);
    if (!peer.sin_port || !BIO_ADDR_rawaddress(addr.get(), &peer.sin_addr, &size) ||
        size != sizeof(peer.sin_addr) || peer.sin_addr.s_addr == local.sin_addr.s_addr ||
        connect(socket.fd(), reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) != 0)
      return {nullptr, SSL_free};
    return ssl;
  }
};
