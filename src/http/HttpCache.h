/* Copyright © 2014-2017, Fengping Bao <jamol@live.com>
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

#ifndef __HttpCache_H__
#define __HttpCache_H__

#include "httpdefs.h"
#include "kmbuffer.h"
#include "utils/LruCache.h"

#include <cstdint>
#include <memory>
#include <vector>
#include <chrono>
#include <mutex>

using namespace std::chrono;

KUMA_NS_BEGIN

class HttpCache
{
public:
    struct Stats
    {
        size_t entries = 0;
        size_t bytes = 0;      // estimated payload currently held
        uint64_t evictions = 0;
        uint64_t expirations = 0;
    };

    bool getCache(const std::string &key, int &status_code, HeaderVector &headers, KMBuffer &body);
    //void setCache(const std::string &key, int status_code, HeaderVector headers, const uint8_t *body, size_t body_size);
    void setCache(const std::string &key, int status_code, HeaderVector headers, KMBuffer &body);
    Stats getStats() const;
    
    static HttpCache& instance();
    static bool isCacheable(const std::string &method, const HeaderVector &headers);
    static int getMaxAgeOfCache(const HeaderVector &headers);
    
protected:
    HttpCache();
    
protected:
    class CacheRecord
    {
    public:
        CacheRecord(int code, HeaderVector &&h, KMBuffer &b, time_point<steady_clock> recv_time)
            : status_code(code), headers(std::move(h)), body(b.clone()), receive_time(recv_time)
        {
        }
        // Move-only member (body is a unique_ptr): the defaulted move operations
        // are correct, hand-written ones had dropped status_code/max_age.
        CacheRecord(CacheRecord &&other) = default;
        CacheRecord& operator=(CacheRecord &&other) = default;
        CacheRecord(const CacheRecord &) = delete;
        CacheRecord& operator=(const CacheRecord &) = delete;
        
        int status_code = 0;
        HeaderVector headers;
        KMBuffer::Ptr body;
        time_point<steady_clock> receive_time;
    };
    using CacheMap = LruCache<std::string, CacheRecord>;
    
    CacheMap caches_;
    mutable std::mutex mutex_;
};

KUMA_NS_END

#endif /* __HttpCache_H__ */
