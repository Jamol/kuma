/* Copyright (c) 2024, Fengping Bao <jamol@live.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#pragma once

#include "kmdefs.h"
#include "hebdefs.h"
#include "EventLoopImpl.h"
#include "TcpSocketBase.h"
#include "DnsResolver.h"
#include "libkev/src/utils/kmobject.h"
#include "libkev/src/utils/DestroyDetector.h"

KUMA_NS_BEGIN

class HebConnector final : public kev::KMObject, public kev::DestroyDetector
{
public:
    using ConnectCallback = std::function<void(KMError, std::unique_ptr<TcpSocketBase>)>;
    
    HebConnector(const EventLoopPtr &loop);
    ~HebConnector();
    
    KMError start(const std::string &host, uint16_t port, HebConfig config, ConnectCallback cb);
    KMError stop();
    
    EventLoopPtr eventLoop() const { return loop_.lock(); }
    
private:
    void onResolved(KMError err, const std::vector<sockaddr_storage>& addrs);
    void onConnect(KMError err, const std::string &ip);
    void onError(KMError err);
    void cleanup();
    std::string getNextIp();
    void connect(const std::string &ip);
    
private:
    EventLoopWeakPtr    loop_;
    std::string         host_;
    uint16_t            port_;
    ConnectCallback     connect_cb_;
    std::map<std::string, std::unique_ptr<TcpSocketBase>> sockets_;
    bool                connecting_ = false;
    DnsResolver::Token  dns_token_;
    std::unique_ptr<Timer::Impl> timer_;
    std::unique_ptr<Timer::Impl> next_timer_;
    HebConfig           config_;
    std::vector<std::string> ipv6_ips_;
    std::vector<std::string> ipv4_ips_;
};

KUMA_NS_END
