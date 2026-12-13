/* Copyright © 2026, Fengping Bao <jamol@live.com>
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

#ifndef __IovList_H__
#define __IovList_H__

#include "kmdefs.h"
#include "kmbuffer.h"

#if !defined(KUMA_OS_WIN)
# include <sys/uio.h>
#endif

#include <new>

KUMA_NS_BEGIN

/**
 * Flat iovec view over a KMBuffer chain. The list owns the iovec array
 * (stack storage, or a heap fallback when the chain is longer than
 * kStackCapacity) but NOT the bytes: every iov_base points straight into a
 * node's read pointer, nothing is copied.
 *
 * The view is non-owning, so it is only valid while the source chain is
 * untouched. Advancing a node's read pointer (any read from the chain),
 * appending, clearing or resetting the buffer, or destroying it leaves the
 * cached iov_base pointers stale or dangling. Refill with fromBuffer()
 * instead of holding an IovList around; use it at the send call site and let
 * it go out of scope.
 *
 * Typical use:
 *     IovList iovs;
 *     if (iovs.fromBuffer(buf) <= 0) return 0;
 *     return sock.send(iovs.data(), iovs.size());
 */
class IovList
{
public:
    IovList() : iovs_(stack_), cap_(kStackCapacity) {}
    ~IovList() { if (iovs_ != stack_) delete[] iovs_; }

    IovList(const IovList &) = delete;
    IovList &operator=(const IovList &) = delete;

    /**
     * Fills the list from the buffer chain, skipping empty nodes so no iovec
     * entry is wasted. max_iovs > 0 caps the number of entries, which lets a
     * caller respect IOV_MAX; max_iovs <= 0 means no cap. Returns the number of
     * entries filled, 0 for an empty chain or when the allocation failed.
     */
    int fromBuffer(const KMBuffer &buf, int max_iovs = 0)
    {
        int n = 0;
        for (auto it = buf.begin(); it != buf.end(); ++it) {
            if (it->length() != 0) {
                ++n;
            }
        }
        if (max_iovs > 0 && n > max_iovs) {
            n = max_iovs;
        }
        count_ = 0;
        bytes_ = 0;
        if (n == 0) {
            return 0;
        }
        if (n > cap_ && !reserve(n)) {
            return 0;
        }
        int i = 0;
        size_t bytes = 0;
        for (auto it = buf.begin(); it != buf.end() && i < n; ++it) {
            size_t len = it->length();
            if (len == 0) {
                continue;
            }
            iovs_[i].iov_base = static_cast<char*>(it->readPtr());
            iovs_[i].iov_len = static_cast<decltype(iovs_[0].iov_len)>(len);
            bytes += len;
            ++i;
        }
        count_ = i;
        bytes_ = bytes;
        return i;
    }

    iovec *data() { return iovs_; }
    const iovec *data() const { return iovs_; }
    int size() const { return count_; }
    // total payload length, saves the caller another pass over the entries
    size_t bytes() const { return bytes_; }
    bool empty() const { return count_ == 0; }

private:
    enum { kStackCapacity = 8 };

    bool reserve(int n)
    {
        if (n <= cap_) {
            return true;
        }
        iovec *v = new (std::nothrow) iovec[n];
        if (!v) {
            return false;
        }
        if (iovs_ != stack_) {
            delete[] iovs_;
        }
        iovs_ = v;
        cap_ = n;
        return true;
    }

    iovec  stack_[kStackCapacity];
    iovec *iovs_;
    int     cap_;
    int     count_{0};
    size_t  bytes_{0};
};

KUMA_NS_END

#endif /* __IovList_H__ */
