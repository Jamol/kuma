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

#include "HttpCache.h"
#include "libkev/src/utils/kmtrace.h"
#include "libkev/src/utils/utils.h"
#include "utils/utils.h"

KUMA_NS_USING

namespace {

// Bounds for the process wide HTTP object cache.  Keys are URLs chosen by the
// caller (and, for redirects/proxying, ultimately by peers), so an unbounded map
// was a one-line memory exhaustion.
//  - 32 MB total / 512 objects: a small cache by design, it exists to serve
//    repeated requests for the same object in flight, not as a full proxy cache;
//  - 4 MB per object: a single large response is not cached at all, otherwise it
//    would evict everything else and (being huge and rare) never pay off.
// Cost is an estimate of the retained bytes (key + header names/values + body);
// it deliberately ignores allocator slack, it only has to be monotonic.
constexpr size_t kMaxHttpCacheBytes = 32u * 1024 * 1024;
constexpr size_t kMaxHttpCacheEntries = 512;
constexpr size_t kMaxHttpCacheEntryBytes = 4u * 1024 * 1024;

size_t cacheCost(const std::string &key, const HeaderVector &headers, size_t body_size)
{
    size_t cost = key.size() + body_size;
    for (auto &kv : headers) {
        cost += kv.first.size() + kv.second.size() + (sizeof(std::string) * 2);
    }
    return cost;
}

} // namespace

HttpCache::HttpCache()
    : caches_(kMaxHttpCacheEntries, kMaxHttpCacheBytes)
{
}

bool HttpCache::getCache(const std::string &key, int &status_code, HeaderVector &headers, KMBuffer &body)
{
    std::lock_guard<std::mutex> g(mutex_);
    auto now_time = steady_clock::now();
    // find() drops the entry if it has expired and refreshes its LRU position.
    // The record stays valid until the next mutation, i.e. for as long as we
    // hold mutex_ here.
    auto *record = caches_.find(key, now_time);
    if (!record) {
        return false;
    }
    status_code = record->status_code;
    headers = record->headers;
    body = *(record->body.get());
    auto age = duration_cast<std::chrono::seconds>(now_time - record->receive_time).count();
    headers.emplace_back("Age", std::to_string(age));
    return true;
}
/*
void HttpCache::setCache(const std::string &key, int status_code, HeaderVector headers, const uint8_t *body, size_t body_size)
{
    HttpBody b;
    if (body && body_size > 0) {
        b.assign(body, body + body_size);
    }
    setCache(key, status_code, std::move(headers), std::move(b));
}
*/
void HttpCache::setCache(const std::string &key, int status_code, HeaderVector headers, KMBuffer &body)
{
    auto max_age = getMaxAgeOfCache(headers);
    auto body_size = body.chainLength();
    KM_INFOTRACE("HttpCache::setCache, key="<<key<<", max_age="<<max_age<<", body="<<body_size);
    if (max_age <= 0) {
        return;
    }
    if (body_size > kMaxHttpCacheEntryBytes) {
        KM_INFOTRACE("HttpCache::setCache, body too large to cache, size=" << body_size);
        return;
    }
    auto cost = cacheCost(key, headers, body_size);
    auto receive_time = steady_clock::now();
    std::lock_guard<std::mutex> g(mutex_);
    caches_.insert(key, CacheRecord(status_code, std::move(headers), body, receive_time),
                   cost, receive_time + seconds(max_age));
}

HttpCache::Stats HttpCache::getStats() const
{
    std::lock_guard<std::mutex> g(mutex_);
    auto s = caches_.getStats();
    Stats stats;
    stats.entries = s.entries;
    stats.bytes = s.cost;
    stats.evictions = s.evictions;
    stats.expirations = s.expirations;
    return stats;
}

HttpCache& HttpCache::instance()
{
    static HttpCache inst;
    return inst;
}

bool HttpCache::isCacheable(const std::string &method, const HeaderVector &headers)
{
    if (kev::is_equal(method, "POST") || kev::is_equal(method, "PUT")) {
        return false;
    }
    bool cacheable = true;
    for (auto &kv : headers) {
        if (kev::is_equal(kv.first, strCacheControl)) {
            auto &directives = kv.second;
            kev::for_each_token(directives, ',', [&cacheable] (std::string &d) {
                if (kev::is_equal(d, "no-store") || kev::is_equal(d, "no-cache")) {
                    cacheable = false;
                    return false;
                }
                return true;
            });
        } else if (kev::is_equal(kv.first, strUpgrade)) {
            return false;
        }
    }
    return cacheable;
}

int HttpCache::getMaxAgeOfCache(const HeaderVector &headers)
{
    int max_age = 0;
    for (auto &kv : headers) {
        if (kev::is_equal(kv.first, strCacheControl)) {
            auto &directives = kv.second;
            kev::for_each_token(directives, ',', [&max_age] (std::string &d) {
                if (kev::is_equal(d, "no-store") || kev::is_equal(d, "no-cache")) {
                    return false;
                }
                auto p = d.find("max-age=");
                if (p != std::string::npos) {
                    auto s = d.substr(p + 8);
                    int64_t age = 0;
                    if (to_int64(s, age) && age > 0) {
                        max_age = static_cast<int>(age > std::numeric_limits<int>::max()
                                                   ? std::numeric_limits<int>::max() : age);
                    } else {
                        KM_WARNTRACE("HttpCache::getMaxAgeOfCache, invalid max-age=" << s);
                    }
                    return false;
                }
                return true;
            });
        }
    }
    return max_age;
}
