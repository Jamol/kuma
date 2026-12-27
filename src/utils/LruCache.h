#ifndef __kuma_lru_cache_h__
#define __kuma_lru_cache_h__

#include "kmdefs.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <list>
#include <unordered_map>
#include <utility>

KUMA_NS_BEGIN

/**
 * Fixed-capacity LRU cache with per-entry expiry.
 *
 * Why this exists: both the DNS record table and the HTTP object cache used to
 * be unbounded std::map.  Any peer able to influence the key (a random host name
 * on every connection, a random URL) could therefore grow the table without
 * limit, and an expired entry was only dropped when the very same key was looked
 * up again, so stale entries also kept their memory forever.
 *
 * Policy:
 *  - capacity is enforced on two axes, entry count and an opaque per-entry
 *    "cost" (bytes for both caches); whichever is exceeded first triggers
 *    eviction;
 *  - eviction order is LRU, where find() counts as a use (a cache hit is what
 *    keeps an entry alive, matches the usual expectation);
 *  - an entry is dropped the moment it is found expired on lookup, and the whole
 *    table is additionally swept every kSweepInterval inserts, so expiry never
 *    depends on the same key being looked up again;
 *  - a single entry whose cost exceeds the entire budget is rejected rather than
 *    inserted, otherwise one oversized object would flush the whole cache and
 *    then be evicted itself.
 *
 * Deliberately not thread-safe: both call sites already hold their own mutex and
 * a cache-local lock would only add a second one to the same critical section.
 *
 * find() returns a bare Value*: it is valid only until the next mutation of the
 * same cache, see its comment.
 *
 * Value must be movable (it is moved in on insert and destroyed on eviction);
 * Key must be copyable (the key is stored both in the hash index and in the list
 * node).
 */
template <typename Key, typename Value,
          typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
class LruCache final
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    struct Stats
    {
        size_t entries = 0;
        size_t cost = 0;
        uint64_t evictions = 0;   // dropped to stay within capacity
        uint64_t expirations = 0; // dropped because the TTL elapsed
    };

    explicit LruCache(size_t max_entries, size_t max_cost)
        : max_entries_(max_entries ? max_entries : 1)
        , max_cost_(max_cost ? max_cost : 1)
    {
    }

    LruCache(const LruCache &) = delete;
    LruCache &operator=(const LruCache &) = delete;

    /// Returns the value for |key| if present and not expired, and marks it as
    /// the most recently used entry.  Returns nullptr otherwise (dropping the
    /// entry if it was merely expired).
    ///
    /// The pointer is owned by the cache: it stays valid only until the next
    /// mutation of this cache (insert/erase/clear/sweep), which may evict that
    /// very node.  Callers must therefore use it inside the same critical
    /// section that holds their lock, and must not store it in a member or
    /// capture it in a callback that outlives the call.
    Value *find(const Key &key, TimePoint now = Clock::now())
    {
        auto it = index_.find(key);
        if (it == index_.end()) {
            return nullptr;
        }
        auto pos = it->second;
        if (pos->expire <= now) {
            dropNode(pos, true);
            return nullptr;
        }
        if (pos != nodes_.begin()) {
            nodes_.splice(nodes_.begin(), nodes_, pos);
        }
        return &pos->value;
    }

    /// Inserts or replaces |key|.  |expire| defaults to "never"; pass
    /// now() + ttl for entries that must time out.
    void insert(Key key, Value value, size_t cost, TimePoint expire = TimePoint::max())
    {
        if (cost > max_cost_) {
            // Cannot fit even into an empty cache.
            return;
        }
        auto it = index_.find(key);
        if (it != index_.end()) {
            auto pos = it->second;
            cost_ -= pos->cost;
            pos->value = std::move(value);
            pos->cost = cost;
            pos->expire = expire;
            cost_ += cost;
            if (pos != nodes_.begin()) {
                nodes_.splice(nodes_.begin(), nodes_, pos);
            }
        } else {
            nodes_.emplace_front(Node{std::move(key), std::move(value), cost, expire});
            index_.emplace(nodes_.front().key, nodes_.begin());
            cost_ += cost;
        }

        // Expired entries must not have to wait for their own key to be looked
        // up again -- that is exactly what let a flood of distinct keys keep
        // dead entries resident.  Sweep periodically, and always before
        // evicting live entries to make room (dropping the dead is free).
        if (++inserts_since_sweep_ >= kSweepInterval
            || nodes_.size() > max_entries_ || cost_ > max_cost_) {
            sweep(Clock::now());
        }
        evictToCapacity();
    }

    bool erase(const Key &key)
    {
        auto it = index_.find(key);
        if (it == index_.end()) {
            return false;
        }
        auto pos = it->second;
        cost_ -= pos->cost;
        index_.erase(it);
        nodes_.erase(pos);
        return true;
    }

    void clear()
    {
        nodes_.clear();
        index_.clear();
        cost_ = 0;
        inserts_since_sweep_ = 0;
    }

    /// Drops every entry whose TTL has elapsed.  Called automatically during
    /// insert(); exposed for tests and for an explicit maintenance tick.
    size_t sweep(TimePoint now = Clock::now())
    {
        size_t dropped = 0;
        for (auto it = nodes_.begin(); it != nodes_.end(); ) {
            if (it->expire <= now) {
                auto pos = it++;
                dropNode(pos, true);
                ++dropped;
            } else {
                ++it;
            }
        }
        inserts_since_sweep_ = 0;
        return dropped;
    }

    size_t size() const { return nodes_.size(); }
    size_t cost() const { return cost_; }
    size_t maxEntries() const { return max_entries_; }
    size_t maxCost() const { return max_cost_; }

    Stats getStats() const
    {
        Stats s;
        s.entries = nodes_.size();
        s.cost = cost_;
        s.evictions = evictions_;
        s.expirations = expirations_;
        return s;
    }

private:
    struct Node
    {
        Key key;
        Value value;
        size_t cost;
        TimePoint expire;
    };
    using NodeList = std::list<Node>;
    using Index = std::unordered_map<Key, typename NodeList::iterator, Hash, Equal>;

    void dropNode(typename NodeList::iterator pos, bool expired)
    {
        cost_ -= pos->cost;
        index_.erase(pos->key);
        nodes_.erase(pos);
        if (expired) {
            ++expirations_;
        } else {
            ++evictions_;
        }
    }

    void evictToCapacity()
    {
        // The newest entry sits at the front, so it is the last one considered.
        while ((nodes_.size() > max_entries_ || cost_ > max_cost_) && nodes_.size() > 1) {
            dropNode(std::prev(nodes_.end()), false);
        }
    }

    static constexpr size_t kSweepInterval = 64;

    NodeList nodes_;      // front = most recently used
    Index index_;
    size_t max_entries_;
    size_t max_cost_;
    size_t cost_ = 0;
    size_t inserts_since_sweep_ = 0;
    uint64_t evictions_ = 0;
    uint64_t expirations_ = 0;
};

KUMA_NS_END

#endif /* __kuma_lru_cache_h__ */
