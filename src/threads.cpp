// Threads, locks and futexes of the phone's C library.
#include "guest.h"

#include <io.h>
#include <process.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include "host.h"
#include "jni.h"
#include "libc.h"

struct Thread {
    HANDLE handle = nullptr;
    u64 fn = 0, arg = 0, result = 0;
    std::atomic<int> refs{2};  // the running thread and the owner of the pthread_t
    void drop() {
        if (--refs) return;
        if (handle) CloseHandle(handle);
        delete this;
    }
};

struct Timespec { i64 sec, nsec; };

static constexpr int kKeys = 512;
static std::mutex key_lock;
static struct { bool used; u64 destroy; } keys[kKeys];

static Thread* self() {
    Cpu& c = cpu();
    if (!c.self) c.self = new Thread;
    return (Thread*)c.self;
}

// Runs the destructors of the thread's values and gives its Cpu back.
static void finish_thread() {
    Cpu& c = cpu();
    for (int round = 0; round < 4; round++) {
        bool any = false;
        for (size_t k = 0; k < c.specific.size(); k++) {
            void* v = c.specific[k];
            u64 destroy = k < kKeys && keys[k].used ? keys[k].destroy : 0;
            if (!v || !destroy) continue;
            c.specific[k] = nullptr;
            any = true;
            guest_call(destroy, v);
        }
        if (!any) break;
    }
    cpu_release();
}

static unsigned __stdcall thread_main(void* p) {
    Thread* t = (Thread*)p;
    cpu().self = t;
    {
        LocalFrame frame;
        t->result = guest_call(t->fn, t->arg);
    }
    finish_thread();
    t->drop();
    return 0;
}

static int create(Thread** out, void*, u64 fn, u64 arg) {
    Thread* t = new Thread;
    t->fn = fn;
    t->arg = arg;
    t->handle = (HANDLE)_beginthreadex(nullptr, 1 << 20, thread_main, t, CREATE_SUSPENDED | STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!t->handle) return kEAGAIN;
    *out = t;
    ResumeThread(t->handle);
    return 0;
}

// Zero is a valid unlocked object for SRWLOCK and CONDITION_VARIABLE, as for the phone's types.
struct Mutex {  // 40 bytes there
    u32 type;   // the static initialisers of the phone: 0x4000 recursive, 0x8000 error checking
    u32 owner;
    SRWLOCK lock;
    u32 count;
};

static u32 thread_id() { return GetCurrentThreadId(); }

static int lock(Mutex* m) {
    if (m->type && m->owner == thread_id()) {
        if (m->type != 0x4000) return kEDEADLK;
        m->count++;
        return 0;
    }
    AcquireSRWLockExclusive(&m->lock);
    m->owner = thread_id();
    return 0;
}

static int try_lock(Mutex* m) {
    if (m->type && m->owner == thread_id()) {
        if (m->type != 0x4000) return kEBUSY;
        m->count++;
        return 0;
    }
    if (!TryAcquireSRWLockExclusive(&m->lock)) return kEBUSY;
    m->owner = thread_id();
    return 0;
}

static int unlock(Mutex* m) {
    if (m->type && m->count && m->owner == thread_id()) { m->count--; return 0; }
    m->owner = 0;
    ReleaseSRWLockExclusive(&m->lock);
    return 0;
}

static bool wait(CONDITION_VARIABLE* v, Mutex* m, DWORD ms) {
    u32 count = m->count;
    m->owner = m->count = 0;
    bool ok = SleepConditionVariableSRW(v, &m->lock, ms, 0);
    m->owner = thread_id();
    m->count = count;
    return ok;
}

static DWORD until(const Timespec* t) {
    i64 ns = t->sec * 1000000000 + t->nsec - (i64)unix_nanoseconds();
    return ns <= 0 ? 0 : (DWORD)std::min<i64>((ns + 999999) / 1000000, 0x7fffffff);
}

struct RwLock { SRWLOCK lock; u32 writer; };  // 56 bytes there

static i64 futex(u32* at, int op, u32 value, const Timespec* timeout) {
    switch (op & 0x7f) {
    case 0: case 9: {  // WAIT, WAIT_BITSET (with an absolute time)
        DWORD ms = INFINITE;
        if (timeout) {
            i64 ns = timeout->sec * 1000000000 + timeout->nsec;
            if ((op & 0x7f) == 9) ns -= (i64)(op & 0x100 ? unix_nanoseconds() : nanoseconds());
            ms = ns <= 0 ? 0 : (DWORD)std::min<i64>((ns + 999999) / 1000000, 0x7fffffff);
        }
        if (std::atomic_ref(*at).load() != value) return fail(kEAGAIN);
        return WaitOnAddress(at, &value, 4, ms) ? 0 : fail(kETIMEDOUT);
    }
    case 1: case 10:  // WAKE, WAKE_BITSET
        if (value == 1) WakeByAddressSingle(at);
        else WakeByAddressAll(at);
        return value == 1;
    }
    logf("futex operation %d is not supported", op);
    return fail(kENOSYS);
}

static void guest_syscall(Cpu& c) {
    i64 r;
    switch (c.r[0]) {
    case 98: r = futex((u32*)c.r[1], (int)c.r[2], (u32)c.r[3], (Timespec*)c.r[4]); break;
    case 178: r = thread_id(); break;
    case 172: r = GetCurrentProcessId(); break;
    case 278: random_bytes((void*)c.r[1], c.r[2]); r = (i64)c.r[2]; break;
    default: logf("system call %d is not supported", (int)c.r[0]); r = fail(kENOSYS);
    }
    c.r[0] = (u64)r;
}

void kernel_call(Cpu& c) {
    i64 r;
    switch (c.r[8]) {
    case 82: r = FlushFileBuffers((HANDLE)_get_osfhandle((int)c.r[0])) ? 0 : -kEBADF; break;
    case 178: r = thread_id(); break;
    case 198: r = -kEACCES; break;  // socket
    case 278: random_bytes((void*)c.r[0], c.r[1]); r = (i64)c.r[1]; break;
    default: die("system call %d is not supported", (int)c.r[8]);
    }
    c.r[0] = (u64)r;
}

void init_threads() {
    bind("pthread_create", create);
    bind("pthread_join", +[](Thread* t, u64* result) {
        WaitForSingleObject(t->handle, INFINITE);
        if (result) *result = t->result;
        t->drop();
        return 0;
    });
    bind("pthread_detach", +[](Thread* t) { t->drop(); return 0; });
    bind("pthread_self", self);
    bind("pthread_equal", +[](u64 a, u64 b) -> int { return a == b; });
    bind("pthread_attr_init", +[](u8* a) { memset(a, 0, 56); return 0; });
    for (const char* n : {"pthread_attr_setschedparam", "pthread_attr_setschedpolicy"}) bind(n, +[](void*, u64) { return 0; });
    bind("pthread_getschedparam", +[](u64, int* policy, int* priority) { *policy = *priority = 0; return 0; });
    bind("sched_yield", +[] { SwitchToThread(); return 0; });

    bind("pthread_key_create", +[](int* key, u64 destroy) {
        std::lock_guard l(key_lock);
        for (int k = 1; k < kKeys; k++)
            if (!keys[k].used) { keys[k] = {true, destroy}; *key = k; return 0; }
        return (int)kEAGAIN;
    });
    bind("pthread_key_delete", +[](int key) { std::lock_guard l(key_lock); keys[key] = {}; return 0; });
    bind("pthread_getspecific", +[](u32 key) -> void* { auto& s = cpu().specific; return key < s.size() ? s[key] : nullptr; });
    bind("pthread_setspecific", +[](u32 key, void* v) {
        auto& s = cpu().specific;
        if (key >= s.size()) s.resize(key + 1);
        s[key] = v;
        return 0;
    });
    bind_raw("pthread_once", [](Cpu& c) {
        u32* state = (u32*)c.r[0];
        u64 fn = c.r[1];
        std::atomic_ref s(*state);
        for (;;) {
            u32 now = s.load();
            if (now == 2) break;
            if (now == 0) {
                if (!s.compare_exchange_strong(now, 1)) continue;
                guest_call(fn);
                s = 2;
                WakeByAddressAll(state);
                break;
            }
            WaitOnAddress(state, &now, 4, INFINITE);
        }
        c.r[0] = 0;
    }, Runs::outside);

    bind("pthread_mutexattr_init", +[](i64* a) { *a = 0; return 0; });
    bind("pthread_mutexattr_destroy", +[](i64*) { return 0; });
    bind("pthread_mutexattr_settype", +[](i64* a, int type) { *a = type; return 0; });
    bind("pthread_mutex_init", +[](Mutex* m, const i64* a) { memset(m, 0, 40); if (a) m->type = (u32)(*a & 3) << 14; return 0; });
    bind("pthread_mutex_destroy", +[](Mutex*) { return 0; });
    bind("pthread_mutex_lock", lock);
    bind("pthread_mutex_trylock", try_lock);
    bind("pthread_mutex_unlock", unlock);

    bind("pthread_cond_init", +[](u8* v, void*) { memset(v, 0, 48); return 0; });
    bind("pthread_cond_destroy", +[](void*) { return 0; });
    bind("pthread_cond_signal", +[](CONDITION_VARIABLE* v) { WakeConditionVariable(v); return 0; });
    bind("pthread_cond_broadcast", +[](CONDITION_VARIABLE* v) { WakeAllConditionVariable(v); return 0; });
    bind("pthread_cond_wait", +[](CONDITION_VARIABLE* v, Mutex* m) { wait(v, m, INFINITE); return 0; });
    bind("pthread_cond_timedwait", +[](CONDITION_VARIABLE* v, Mutex* m, const Timespec* t) -> int { return wait(v, m, until(t)) ? 0 : kETIMEDOUT; });

    bind("pthread_rwlock_init", +[](u8* l, void*) { memset(l, 0, 56); return 0; });
    bind("pthread_rwlock_destroy", +[](void*) { return 0; });
    bind("pthread_rwlock_rdlock", +[](RwLock* l) { AcquireSRWLockShared(&l->lock); return 0; });
    bind("pthread_rwlock_wrlock", +[](RwLock* l) { AcquireSRWLockExclusive(&l->lock); l->writer = thread_id(); return 0; });
    bind("pthread_rwlock_unlock", +[](RwLock* l) {
        if (l->writer == thread_id()) { l->writer = 0; ReleaseSRWLockExclusive(&l->lock); }
        else ReleaseSRWLockShared(&l->lock);
        return 0;
    });

    bind("sem_init", +[](u32* s, int, u32 value) { *s = value; return 0; });
    bind("sem_destroy", +[](u32*) { return 0; });
    bind("sem_post", +[](u32* s) { std::atomic_ref(*s)++; WakeByAddressSingle(s); return 0; });
    bind("sem_wait", +[](u32* s) {
        std::atomic_ref a(*s);
        for (u32 now = a.load();;) {
            if (!now) { WaitOnAddress(s, &now, 4, INFINITE); now = a.load(); continue; }
            if (a.compare_exchange_weak(now, now - 1)) return 0;
        }
    });
    bind_raw("syscall", guest_syscall);
}
