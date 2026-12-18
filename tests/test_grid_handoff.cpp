#ifdef NDEBUG
#undef NDEBUG
#endif
#include "render/grid_handoff.h"
#include <cassert>
#include <future>
#include <thread>

int main()
{
    vcs::GridHandoff gate;
    std::recursive_mutex context;
    {
        std::unique_lock lock(context);
        assert(!gate.offer(lock));
        assert(gate.request());
        assert(!gate.request());
        // A missing GUI must not stop future decoder submissions.
        assert(gate.offer(lock));
        assert(lock.owns_lock());
        assert(!gate.offer(lock));
    }

    // Model four producers continuously re-acquiring the same context.
    // Retry across scheduler preemptions. No producer may proceed unprotected.
    unsigned served = 0;
    for (int attempt = 0; attempt < 20; ++attempt) {
        std::promise<void> entered;
        auto started = entered.get_future();
        assert(gate.request());
        bool gridActive = false;
        std::thread first([&] {
            std::unique_lock lock(context);
            entered.set_value();
            gate.offer(lock);
            assert(lock.owns_lock() && !gridActive);
        });
        started.wait();
        auto worker = [&] {
            std::unique_lock lock(context);
            gate.offer(lock);
            assert(lock.owns_lock() && !gridActive);
        };
        std::thread b(worker), c(worker), d(worker);
        {
            std::unique_lock lock(context);
            gridActive = true;
            if (gate.finish()) ++served;
            std::this_thread::yield();
            gridActive = false;
        }
        first.join();
        b.join();
        c.join();
        d.join();
        assert(!gate.finish());
    }
    assert(served > 0);
}
