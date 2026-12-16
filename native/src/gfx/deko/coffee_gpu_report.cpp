// Compile only with native/gpu_report.py and the matching release SDK.
// Include private types before replacing the warning sink. DEBUG changes the
// layout of Device and would also enable driver checks outside this report.
#include "dk_device.h"
#include "dk_queue.h"
#include "nv_device.h"
#include "method_names.h"
#include <stdio.h>

#if defined(DEBUG) || !defined(NDEBUG) || !defined(__SWITCH2__) || !DK_GPU_AMPERE
#error "The CoffeePort GPU reporter requires the Switch 2 release SDK"
#endif

// main_switch::start redirects stderr to the per-session log. Write directly
// so the diagnostic survives a fatal queue error before the next frame.
#undef DK_WARNING
#define DK_WARNING(format, ...)                                      \
    do {                                                             \
        fprintf(stderr, "[gpu] " format "\n", ##__VA_ARGS__);        \
        fflush(stderr);                                              \
    } while (0)

#include "ampere/gpu_error.cpp"

// In the release library an error while creating a GPU block can go
// directly to diagAbortWithResult, bypassing abort() and the debug callback.
// Only wrap the SDK's external RaiseError calls. Forward the same result
// to its original noreturn path, irrespective of whether the log was writable.
extern "C" [[noreturn]] void __real__ZN2dk6detail10RaiseErrorE8DkResult(DkResult result);
extern "C" [[noreturn]] void __wrap__ZN2dk6detail10RaiseErrorE8DkResult(DkResult result) {
    fprintf(stderr, "[gpu] driver abort result=%u\n", unsigned(result));
    fflush(stderr);
    __real__ZN2dk6detail10RaiseErrorE8DkResult(result);
}
