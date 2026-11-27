#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

// Ticket de-duplication with a validity window and LRU eviction.
//
// The capture layer only needs "do not re-emit the same frame"; this cache is
// about "do not act on the same login ticket twice while the server still
// considers it valid". Entries therefore expire on the QR code's own expiry
// time instead of a fixed window, so a refreshed code can be handled again.
namespace scanner {

class TicketCache {
public:
    static constexpr std::int64_t kNeverExpires = std::numeric_limits<std::int64_t>::max();
    // Entries are dropped once they are this far past their own expiry time, so
    // a bogus far-future value cannot pin memory forever.
    static constexpr std::int64_t kPurgeGraceSeconds = 60;

    explicit TicketCache(std::size_t capacity = 64)
        : capacity_(capacity == 0 ? 1 : capacity) {}

    // Returns false when the ticket was already admitted and has not expired,
    // or when it has been retired. `now` and `expiresAt` are Unix seconds.
    bool admit(const std::string& ticket, std::int64_t expiresAt, std::int64_t now) {
        if (ticket.empty()) return false;
        if (retired_.contains(ticket)) return false;
        if (const auto it = index_.find(ticket); it != index_.end()) {
            const auto node = it->second;
            if (now < node->expiresAt) {
                lru_.splice(lru_.begin(), lru_, node);
                node->lastSeen = now;
                return false;
            }
            erase(node);
        }
        if (expiresAt == kNeverExpires) expiresAt = kNeverExpires;
        lru_.push_front(Node{ticket, expiresAt, now});
        index_[ticket] = lru_.begin();
        while (lru_.size() > capacity_) {
            index_.erase(lru_.back().ticket);
            lru_.pop_back();
        }
        return true;
    }

    // Retired tickets are never admitted again for this session: a login ticket
    // is one-shot, so once it has been confirmed (or is known expired) a game
    // screen that still shows it must not trigger another confirmation.
    void retire(const std::string& ticket) {
        if (ticket.empty() || !retired_.insert(ticket).second) return;
        retiredOrder_.push_back(ticket);
        while (retiredOrder_.size() > capacity_) {
            retired_.erase(retiredOrder_.front());
            retiredOrder_.pop_front();
        }
        if (const auto it = index_.find(ticket); it != index_.end()) erase(it->second);
    }

    // Tickets the user explicitly cancelled for auto-confirm. Kept for the
    // session so the same code is not auto-confirmed a second time.
    void suppress(const std::string& ticket) {
        if (ticket.empty() || !suppressed_.insert(ticket).second) return;
        suppressedOrder_.push_back(ticket);
        while (suppressedOrder_.size() > capacity_) {
            suppressed_.erase(suppressedOrder_.front());
            suppressedOrder_.pop_front();
        }
    }

    bool isSuppressed(const std::string& ticket) const { return suppressed_.contains(ticket); }

    void clear() {
        lru_.clear();
        index_.clear();
        suppressed_.clear();
        suppressedOrder_.clear();
        // Retirement survives clear(): a consumed ticket is dead on the server
        // for good, and the scan session is restarted after every login, which
        // must not resurrect the code the game screen may still be showing.
    }

    std::size_t size() const { return lru_.size(); }
    std::size_t suppressedSize() const { return suppressed_.size(); }
    std::size_t retiredSize() const { return retired_.size(); }

    // Drops entries well past their expiry. Cheap enough to call from admit().
    void prune(std::int64_t now) {
        for (auto it = index_.begin(); it != index_.end();) {
            auto node = it->second;
            const std::int64_t expiresAt = node->expiresAt;
            const bool stale = expiresAt != kNeverExpires && now > expiresAt + kPurgeGraceSeconds;
            if (!stale) {
                ++it;
                continue;
            }
            it = index_.erase(it);
            lru_.erase(node);
        }
    }

private:
    struct Node {
        std::string ticket;
        std::int64_t expiresAt = 0;
        std::int64_t lastSeen = 0;
    };

    void erase(typename std::list<Node>::iterator node) {
        index_.erase(node->ticket);
        lru_.erase(node);
    }

    std::size_t capacity_;
    std::list<Node> lru_;
    std::unordered_map<std::string, std::list<Node>::iterator> index_;
    std::unordered_set<std::string> suppressed_;
    std::deque<std::string> suppressedOrder_;
    std::unordered_set<std::string> retired_;
    std::deque<std::string> retiredOrder_;
};
} // namespace scanner
