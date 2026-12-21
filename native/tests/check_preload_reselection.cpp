/*
 * CoffeePort 0.4.23, independent host test. Uses no game or console.
 * Build from the repository root with a C++20 compiler.
 * clang++ -std=c++20 -I native/src native/tests/check_preload_reselection.cpp -o check_preload_reselection.exe
 * Exit 1 reproduces the problem. Exit 0 requires correct selection in both cases.
 */
#include "coffee_files.h"
#include <iostream>

int main() {
    using namespace coffee_files;
    const uint8_t digest[32] = {};
    int failures = 0;
    for (bool cold : {false, true}) {
        Plan plan;
        plan.cold = cold;
        plan.list = {
            {900, digest, "content/a", true, 64},
            {700, digest, "content/b", true, 0}
        };
        plan.ram = 1600;
        fit(plan, 1000);
        if (plan.ram != 900) {
            std::cerr << "Initial selection should retain the high-priority file.\n";
            return 2;
        }
        Cache storage;
        reserve(plan, storage, 800, std::malloc);
        const auto kept = std::count_if(plan.list.begin(), plan.list.end(),
            [](const Entry& file){ return file.keep && file.name=="content/b"; });
        const bool ok = kept==1 && plan.ram==700 && storage.capacity==700 &&
            (!cold || plan.count==2);
        std::cout << (cold ? "cold" : "warm") << " expected=700 reserved=" << storage.capacity
                  << " retained_b=" << kept << " status=" << (ok ? "PASS" : "FAIL") << '\n';
        if (!ok) ++failures;
    }
    return failures ? 1 : 0;
}
