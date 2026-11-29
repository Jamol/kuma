/* Copyright (c) 2014-2026, Fengping Bao <jamol@live.com>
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
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
* SOFTWARE.
*/

#ifndef __SocketHandle_H__
#define __SocketHandle_H__

#include "kmdefs.h"
#include "EventLoopImpl.h"

KUMA_NS_BEGIN

class SocketHandle
{
public:
    explicit SocketHandle(const EventLoopPtr &loop);
    SocketHandle(const SocketHandle&) = delete;
    SocketHandle(SocketHandle&&) = delete;
    virtual ~SocketHandle();

    SocketHandle& operator= (const SocketHandle&) = delete;
    SocketHandle& operator= (SocketHandle&&) = delete;

    SOCKET_FD getSocketFd() const { return fd_; }
    int getSocketFamily() const { return sock_family_; }
    EventLoopPtr eventLoop() const { return loop_.lock(); }

protected:
    virtual SOCKET_FD createFd(int addr_family, int sock_type, int sock_proto);
    virtual bool registerFd(SOCKET_FD fd);
    virtual void unregisterFd(SOCKET_FD fd, bool close_fd);
    virtual void ioReady(KMEvent events, void *ol, size_t io_size) = 0;

    // unregister and close fd_; safe to call when there is no fd
    void closeFd();
    // unregister fd_ without closing it and hand it to the caller
    void releaseFd(SOCKET_FD &fd);

protected:
    SOCKET_FD           fd_{ INVALID_FD };
    int                 sock_family_{ 2/*AF_INET*/ };
    EventLoopWeakPtr    loop_;
    bool                registered_{ false };
    kev::IOEventData    event_data_{ nullptr };
};

KUMA_NS_END

#endif
