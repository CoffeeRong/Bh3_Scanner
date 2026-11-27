#include "scan/ticket_cache.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>

using scanner::TicketCache;

int main() {
    // Same ticket while the code is still valid is refused.
    {
        TicketCache cache;
        assert(cache.admit("t1", 1000, 100));
        assert(!cache.admit("t1", 1000, 200));
        assert(cache.size() == 1);
        assert(!cache.admit("", 1000, 200));
    }
    // Expiry releases the ticket so a refreshed code is handled again.
    {
        TicketCache cache;
        assert(cache.admit("t1", 1000, 900));
        assert(!cache.admit("t1", 1000, 999));
        assert(cache.admit("t1", 2000, 1000));
    }
    // Never-expiring entries must not overflow the purge arithmetic.
    {
        TicketCache cache;
        assert(cache.admit("forever", TicketCache::kNeverExpires, 0));
        cache.prune(std::numeric_limits<std::int64_t>::max());
        assert(cache.size() == 1);
    }
    // LRU keeps the recently used tickets and forgets the rest.
    {
        TicketCache cache(2);
        assert(cache.admit("a", 5000, 100));
        assert(cache.admit("b", 5000, 100));
        assert(!cache.admit("a", 5000, 110)); // touches a
        assert(cache.admit("c", 5000, 120));  // evicts b
        assert(cache.size() == 2);
        assert(cache.admit("b", 5000, 130)); // b was forgotten
    }
    // Suppression is session scoped and bounded.
    {
        TicketCache cache(2);
        cache.suppress("x");
        cache.suppress("x");
        assert(cache.isSuppressed("x"));
        assert(cache.suppressedSize() == 1);
        cache.suppress("y");
        cache.suppress("z"); // evicts x
        assert(cache.suppressedSize() == 2);
        assert(!cache.isSuppressed("x"));
        cache.clear();
        assert(cache.size() == 0 && cache.suppressedSize() == 0);
    }
    // Retired tickets (confirmed or known expired) are never admitted again,
    // even after their dedupe entry would have expired.
    {
        TicketCache cache;
        assert(cache.admit("done", 1000, 100));
        cache.retire("done");
        assert(!cache.admit("done", 1000, 200));
        assert(!cache.admit("done", 1000, 100000)); // far past expiry
        assert(cache.retiredSize() == 1);
        cache.retire("done");
        assert(cache.retiredSize() == 1);
        // An unknown ticket is unaffected; retiring an unseen ticket works too.
        assert(cache.admit("fresh", 1000, 100));
        cache.retire("unseen");
        assert(!cache.admit("unseen", 1000, 100));
        cache.clear();
        assert(cache.retiredSize() == 2); // retirement survives clear()
        assert(!cache.admit("done", 1000, 100));
        assert(!cache.admit("unseen", 1000, 100));
    }
    // Pruning waits for the grace period past expiry.
    {
        TicketCache cache;
        assert(cache.admit("p", 1000, 0));
        cache.prune(1001);
        assert(cache.size() == 1);
        cache.prune(1000 + TicketCache::kPurgeGraceSeconds);
        assert(cache.size() == 1);
        cache.prune(1000 + TicketCache::kPurgeGraceSeconds + 1);
        assert(cache.size() == 0);
    }
    std::cout << "Ticket cache tests passed\n";
}
