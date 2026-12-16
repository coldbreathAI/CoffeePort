// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>

namespace coffee_compiler {
// A transient allocation failure in the compiler's first self-test must not
// terminate the process. Retry once, before starting optional threads.
template<class Test,class Pause>
bool warm(Test test,Pause pause) {
    try { return test(); }
    catch(const std::bad_alloc&) { pause(); }
    try { return test(); }
    catch(const std::bad_alloc&) { return false; }
}

// Synchronize the compiler's first-use allocations with startup regardless of
// preparation mode, including when a warm inventory has almost no work to do.
template<class Ready>
bool ready(std::condition_variable& cv,std::mutex& mutex,Ready done,
           std::chrono::milliseconds timeout=std::chrono::seconds(5)) {
    std::unique_lock lock(mutex);
    return cv.wait_for(lock,timeout,done);
}
}
