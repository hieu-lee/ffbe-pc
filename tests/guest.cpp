// ARM64 code for exvius.exe --selftest. Built without a C library: it uses the imports of the
// port and the C++ runtime inside libgame.so, exactly like the game.
typedef unsigned long u64;
extern "C" {
void qsort(void*, u64, u64, int (*)(const void*, const void*));
int snprintf(char*, u64, const char*, ...);
int sscanf(const char*, const char*, ...);
int strcmp(const char*, const char*);
int setjmp(long*);
void longjmp(long*, int);
int pthread_create(long*, const void*, void* (*)(void*), void*);
int pthread_join(long, void**);
int pthread_mutex_lock(void*);
int pthread_mutex_unlock(void*);
int pthread_once(int*, void (*)());
int pthread_key_create(int*, void (*)(void*));
int pthread_setspecific(int, const void*);
u64 mbsrtowcs(unsigned*, const char**, u64, void*);
void srand(unsigned);
int rand();
long timegm(void*);
void* gmtime_r(const long*, void*);
}

static int value;
struct Setter { Setter() { value = 42; } } setter;

extern "C" int constructed() { return value; }
extern "C" long many_arguments(long a, long b, long c, long d, long e, long f, long g, long h) {
    return a * 1 + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}
extern "C" double scale(float a, double b) { return a * b; }

extern "C" int sorted() {
    int v[] = {5, 3, 9, 1, 7};
    qsort(v, 5, 4, [](const void* a, const void* b) { return *(int*)a - *(int*)b; });
    for (int i = 0; i < 4; i++)
        if (v[i] > v[i + 1]) return 0;
    return 1;
}

__attribute__((noinline)) static void thrower(int x) { throw x + 1000; }
__attribute__((noinline)) static void between(int x) {
    struct Counter { ~Counter() { value++; } } counter;
    thrower(x);
}
extern "C" int caught(int x) {
    value = 0;
    try {
        between(x);
    } catch (int e) {
        return value == 1 ? e : -1;
    }
    return 0;
}

static long jump[32];
__attribute__((noinline)) static void jumper() { longjmp(jump, 5); }
extern "C" int jumped() {
    int r = setjmp(jump);
    if (!r) jumper();
    return r;
}

static int counter;
static long plain;
static long mutex[5];
extern "C" int threads() {
    long t[4];
    counter = 0, plain = 0;
    for (auto& x : t)
        pthread_create(&x, nullptr, [](void*) -> void* {
            for (int i = 0; i < 50000; i++) {
                __atomic_fetch_add(&counter, 1, __ATOMIC_SEQ_CST);
                pthread_mutex_lock(mutex);
                plain++;
                pthread_mutex_unlock(mutex);
            }
            return nullptr;
        }, nullptr);
    for (auto x : t) pthread_join(x, nullptr);
    return counter + (int)plain;
}

static int once, key, runs;
extern "C" int once_and_keys() {
    long t;
    pthread_key_create(&key, [](void* v) { runs += (int)(long)v; });
    pthread_create(&t, nullptr, [](void*) -> void* {
        for (int i = 0; i < 3; i++) pthread_once(&once, [] { runs++; });
        pthread_setspecific(key, (void*)2);
        return nullptr;
    }, nullptr);
    pthread_join(t, nullptr);
    return runs;
}

extern "C" const char* printed() {
    static char b[200];
    snprintf(b, sizeof b, "%d|%4d|%lx|%.3f|%Lf|%s|%d|%c|%ld|%%|%g", -7, 42, ~0ul, 3.25, 1.5L, "abc", 9, 'x', 12345678901L, 1e100);
    return b;
}

extern "C" int scanned() {
    int a = 0;
    float f = 0;
    double d = 0;
    char word[16] = {}, set[16] = {};
    long big = 0;
    int n = sscanf("12 3.5 -0.25 hello [a-c] 9999999999", "%d %f %lf %15s [%[^]]] %ld", &a, &f, &d, word, set, &big);
    return n == 6 && a == 12 && f == 3.5f && d == -0.25 && !strcmp(word, "hello") && !strcmp(set, "a-c") && big == 9999999999;
}

extern "C" int wide() {
    unsigned w[8] = {};
    const char* s = "a\xc3\xa9\xf0\x9f\x98\x80";
    return mbsrtowcs(w, &s, 8, nullptr) == 3 && w[0] == 'a' && w[1] == 0xe9 && w[2] == 0x1f600 && !s;
}

extern "C" int random_values() {
    srand(1);
    return rand() == 1804289383 && rand() == 846930886 && rand() == 1681692777;
}

extern "C" int time_round_trip() {
    const long times[] = {0, 951782400, 1735689599, -86401, 4102444800};
    for (long t : times) {
        long tm[7];
        gmtime_r(&t, tm);
        if (timegm(tm) != t) return 0;
    }
    return 1;
}
