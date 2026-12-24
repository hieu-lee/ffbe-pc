#include "selftest.h"

#include <cmath>

#include "guest.h"
#include "host.h"
#include "jni.h"

static int failures;
static void check(bool ok, const char* what) {
    logf("%s %s", ok ? "ok    " : "FAILED", what);
    failures += !ok;
}

bool run_selftest(const std::wstring& path) {
    static Module test = load_library(narrow(path));
    modules.push_back(&test);
    run_constructors(test);
    auto call = [&](const char* name, auto... a) {
        u64 f = symbol(test, name);
        if (!f) die("the test library has no %s", name);
        return guest_call(f, a...);
    };
    check(call("constructed") == 42, "constructors run");
    check(call("many_arguments", 1, 2, 3, 4, 5, 6, 7, 8) == 204, "integer arguments");
    call("scale", 1.5f, 2.0);
    check(cpu().d(0) == 3.0, "float arguments and results");
    check(call("sorted") == 1, "qsort calls back into guest code");
    check(call("caught", 7) == 1007, "a C++ exception passes two frames and is caught");
    check(call("jumped") == 5, "setjmp and longjmp");
    check(call("threads") == 400000, "four threads count with atomics and with a mutex");
    check(call("once_and_keys") == 3, "pthread_once and thread-specific destructors");
    std::string text = (char*)call("printed");
    check(text == "-7|  42|ffffffffffffffff|3.250|1.500000|abc|9|x|12345678901|%|1e+100", "snprintf with integers, doubles, long double and stack arguments");
    logf("       got: %s", text.c_str());
    check(call("scanned") == 1, "sscanf");
    check(call("wide") == 1, "wide characters are 32 bits, UTF-8 when narrow");
    check(call("random_values") == 1, "rand() is the generator of the phone");
    check(call("time_round_trip") == 1, "gmtime_r and timegm");
    return !failures;
}
