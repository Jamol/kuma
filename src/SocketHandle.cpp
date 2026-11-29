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

#include "SocketHandle.h"
#include "libkev/src/utils/skutils.h"

#if defined(KUMA_OS_WIN)
# include <Ws2tcpip.h>
# include <windows.h>
#elif defined(KUMA_OS_LINUX)
# include <unistd.h>
# include <sys/types.h>
# include <sys/socket.h>
# include <netinet/in.h>
#elif defined(KUMA_OS_MAC)
# include <unistd.h>
# include <sys/types.h>
# include <sys/socket.h>
# include <netinet/in.h>
#else
# error "UNSUPPORTED OS"
#endif

using namespace kuma;

SocketHandle::SocketHandle(const EventLoopPtr &loop)
    : loop_(loop)
{
}

SocketHandle::~SocketHandle()
{
    if (INVALID_FD != fd_) {
        SOCKET_FD fd = fd_;
        fd_ = INVALID_FD;
        shutdown(fd, 2);
        SocketHandle::unregisterFd(fd, true);
    }
}

SOCKET_FD SocketHandle::createFd(int addr_family, int sock_type, int sock_proto)
{
    return ::socket(addr_family, sock_type, sock_proto);
}

bool SocketHandle::registerFd(SOCKET_FD fd)
{
    auto loop = loop_.lock();
    if (loop && fd != INVALID_FD) {
        auto cb = [this](SOCKET_FD, KMEvent ev, void* ol, size_t io_size) {
            ioReady(ev, ol, io_size);
        };
        registered_ = true;
        if (loop->registerFd(fd, kEventNetwork, std::move(cb), event_data_) != kev::Result::OK) {
            registered_ = false;
        }
    }
    return registered_;
}

void SocketHandle::unregisterFd(SOCKET_FD fd, bool close_fd)
{
    if (registered_) {
        registered_ = false;
        auto loop = loop_.lock();
        if (loop && fd != INVALID_FD) {
            loop->unregisterFd(fd, close_fd, event_data_);
            return;
        }
    }
    // unregistered or loop stopped
    if (close_fd && fd != INVALID_FD) {
        kev::SKUtils::close(fd);
    }
}

void SocketHandle::closeFd()
{
    if (INVALID_FD == fd_) {
        return;
    }
    SOCKET_FD fd = fd_;
    fd_ = INVALID_FD;
    shutdown(fd, 2);
    unregisterFd(fd, true);
}

void SocketHandle::releaseFd(SOCKET_FD &fd)
{
    SOCKET_FD fd_old = fd_;
    fd_ = INVALID_FD;
    unregisterFd(fd_old, false);
    fd = fd_old;
}
