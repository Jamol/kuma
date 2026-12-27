#include <gtest/gtest.h>
#include "kmapi.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

using namespace kuma;

// WebSocket frame sending after the chain refactor:
// WebSocket::Impl::sendWsFrame(hdr, const KMBuffer&) sends a buffer chain now
// (an owned node with the frame header plus the payload kept by reference)
// instead of flattening the payload into up to 128 iovecs. Frames must still go
// out byte for byte, for a single node, a few nodes, and a long chain that the
// old implementation rejected with BUFFER_TOO_LONG.

namespace {

std::string pattern(size_t len, size_t offset = 0)
{
    std::string s(len, '\0');
    for (size_t i = 0; i < len; ++i) {
        s[i] = (char)((i + offset) * 31 + 7);
    }
    return s;
}

KMBuffer makeSingle(const std::string &data)
{
    KMBuffer buf(data.size());
    if (!data.empty()) {
        memcpy(buf.writePtr(), data.data(), data.size());
        buf.bytesWritten(data.size());
    }
    return buf;
}

// chain of `nodes` segments, each `seg_len` bytes
KMBuffer makeChain(int nodes, size_t seg_len)
{
    KMBuffer chain;
    for (int i = 0; i < nodes; ++i) {
        std::string s = pattern(seg_len, (size_t)i * seg_len);
        KMBuffer *seg = new KMBuffer(seg_len);
        memcpy(seg->writePtr(), s.data(), seg_len);
        seg->bytesWritten(seg_len);
        chain.append(seg);
    }
    return chain;
}

void appendBuffer(std::string &dst, KMBuffer &buf)
{
    for (auto it = buf.begin(); it != buf.end(); ++it) {
        dst.append(static_cast<const char *>(it->readPtr()), it->length());
    }
}

uint64_t nowMs()
{
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// a kuma gen_client and a kuma server over one loopback connection
class WsPair
{
public:
    bool start(EventLoop *loop)
    {
        loop_ = loop;
        ls_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (ls_ < 0) return false;
        int one = 1;
        setsockopt(ls_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        if (::bind(ls_, (sockaddr *)&sa, sizeof(sa)) != 0) return false;
        if (::listen(ls_, 4) != 0) return false;
        socklen_t sl = sizeof(sa);
        if (::getsockname(ls_, (sockaddr *)&sa, &sl) != 0) return false;
        port_ = ntohs(sa.sin_port);

        client_.reset(new WebSocket(loop));
        client_->setOpenCallback([this](KMError e) {
            if (e == KMError::NOERR) client_open_ = true; else client_error_ = true;
        });
        client_->setDataCallback([this](KMBuffer &buf, bool, bool) { appendBuffer(client_recv_, buf); });
        client_->setErrorCallback([this](KMError) { client_error_ = true; });

        server_.reset(new WebSocket(loop));
        server_->setOpenCallback([this](KMError e) {
            if (e == KMError::NOERR) server_open_ = true; else server_error_ = true;
        });
        server_->setDataCallback([this](KMBuffer &buf, bool, bool) { appendBuffer(server_recv_, buf); });
        server_->setErrorCallback([this](KMError) { server_error_ = true; });

        char url[64];
        snprintf(url, sizeof(url), "ws://127.0.0.1:%u/", (unsigned)port_);
        if (client_->connect(url) != KMError::NOERR) return false;

        int fd = -1;
        uint64_t end = nowMs() + 3000;
        while (fd < 0 && nowMs() < end) {
            loop_->loopOnce(1);
            fd = ::accept(ls_, nullptr, nullptr);
        }
        if (fd < 0) return false;
        if (server_->attachFd(fd, nullptr, [](KMError e) { return e == KMError::NOERR; }) != KMError::NOERR) {
            return false;
        }
        return waitFor([this] { return client_open_ && server_open_; }, 3000);
    }

    void stop()
    {
        if (client_) client_->close();
        if (server_) server_->close();
        if (loop_) loop_->loopOnce(1);
        client_.reset();
        server_.reset();
        if (ls_ >= 0) {
            ::close(ls_);
            ls_ = -1;
        }
    }

    bool waitFor(const std::function<bool()> &pred, int timeout_ms)
    {
        uint64_t end = nowMs() + (uint64_t)timeout_ms;
        for (;;) {
            if (pred()) return true;
            if (nowMs() >= end) return false;
            loop_->loopOnce(1);
        }
    }

    bool bad() const { return client_error_ || server_error_; }
    std::string &serverRecv() { return server_recv_; }
    std::string &clientRecv() { return client_recv_; }
    WebSocket &client() { return *client_; }
    WebSocket &server() { return *server_; }

private:
    EventLoop *loop_{nullptr};
    std::unique_ptr<WebSocket> client_;
    std::unique_ptr<WebSocket> server_;
    bool client_open_{false};
    bool server_open_{false};
    bool client_error_{false};
    bool server_error_{false};
    std::string client_recv_;
    std::string server_recv_;
    int ls_{-1};
    uint16_t port_{0};
};

// flags bit 0 (WS_FLAG_NO_COMPRESS) keeps the negotiated permessage-deflate
// extension out of the way so the raw frame path is exercised; a client side
// send masks the payload in place, hence one fresh buffer per direction
void sendAndVerify(WsPair &pair, const std::function<KMBuffer()> &make, const std::string &expect,
                   const std::string &name, uint32_t flags = 1)
{
    const size_t len = expect.size();

    size_t base = pair.serverRecv().size();
    {
        KMBuffer chain = make();
        int ret = pair.client().send(chain, true, true, flags);
        bool arrived = pair.waitFor([&] { return pair.serverRecv().size() - base >= len; }, 3000);
        std::string got = arrived ? pair.serverRecv().substr(base, len) : std::string();
        EXPECT_GE(ret, 0) << name << " client->server send returned " << ret;
        EXPECT_TRUE(arrived) << name << " client->server payload did not arrive";
        EXPECT_EQ(got, expect) << name << " client->server payload mismatch";
    }

    base = pair.clientRecv().size();
    {
        KMBuffer chain = make();
        int ret = pair.server().send(chain, true, true, flags);
        bool arrived = pair.waitFor([&] { return pair.clientRecv().size() - base >= len; }, 3000);
        std::string got = arrived ? pair.clientRecv().substr(base, len) : std::string();
        EXPECT_GE(ret, 0) << name << " server->client send returned " << ret;
        EXPECT_TRUE(arrived) << name << " server->client payload did not arrive";
        EXPECT_EQ(got, expect) << name << " server->client payload mismatch";
    }
}

class WebSocketFrame_TEST : public ::testing::Test
{
public:
    static EventLoop &getLoop()
    {
        static EventLoop s_loop;
        static bool s_inited = [] {
            kuma::init();
            s_loop.init();
            return true;
        }();
        (void)s_inited;
        return s_loop;
    }

    void SetUp() override
    {
        ASSERT_TRUE(pair_.start(&getLoop())) << "websocket handshake over loopback failed";
    }

    void TearDown() override
    {
        pair_.stop();
    }

protected:
    WsPair pair_;
};

// payload lengths across the 7 bit / 16 bit / 64 bit length encodings
TEST_F(WebSocketFrame_TEST, SingleNodeSizes)
{
    const size_t sizes[] = {0, 1, 125, 126, 4096, 65535, 65536, 200000};
    for (size_t n : sizes) {
        std::string expect = pattern(n);
        SCOPED_TRACE("payload size " + std::to_string(n));
        sendAndVerify(pair_, [&] { return makeSingle(expect); }, expect, "size " + std::to_string(n));
    }
    EXPECT_FALSE(pair_.bad());
}

TEST_F(WebSocketFrame_TEST, MultiNodeChain)
{
    {
        std::string expect;
        for (int i = 0; i < 5; ++i) expect += pattern(1000, (size_t)i * 1000);
        sendAndVerify(pair_, [] { return makeChain(5, 1000); }, expect, "5 x 1000");
    }
    {
        // the old implementation refused chains of more than 128 segments
        std::string expect;
        for (int i = 0; i < 200; ++i) expect += pattern(8, (size_t)i * 8);
        sendAndVerify(pair_, [] { return makeChain(200, 8); }, expect, "200 x 8");
    }
    EXPECT_FALSE(pair_.bad());
}

// flags = 0 lets the negotiated permessage-deflate extension handle the payload
TEST_F(WebSocketFrame_TEST, CompressedPayload)
{
    std::string expect = pattern(20000, 3);
    sendAndVerify(pair_, [&] { return makeSingle(expect); }, expect, "deflate 20000", 0);
    EXPECT_FALSE(pair_.bad());
}

} // namespace
