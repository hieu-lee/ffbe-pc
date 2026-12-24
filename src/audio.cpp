#include "audio.h"

#include <windows.h>
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "guest.h"
#include "host.h"
#include "libc.h"

static constexpr int kRate = 48000, kBlock = 240;  // 5 ms
enum { kSuccess = 0, kParameterInvalid = 2, kBufferInsufficient = 7, kUnsupported = 12 };
enum Interface { kSimpleQueue, kQueue, kEngine, kMetadata, kPlay, kPrefetch, kSeek, kVolume, kInterfaces };

static u64* object_table;
static u64* tables[kInterfaces];

struct Buffer { const u8* data; u32 size; };

// An OpenSL ES object. Guest pointers to its interfaces are the addresses of `object` and `itf[i]`.
struct Sound {
    u64* object = object_table;
    u64* itf[kInterfaces];
    int kind = 0;  // 1 engine, 2 output mix, 3 player
    // player
    std::mutex lock;
    std::deque<Buffer> queue;
    u32 played = 0;       // buffers finished
    u32 at = 0;           // bytes read of the first buffer
    double phase = 0;     // between two input frames
    float last[2] = {}, next[2] = {};
    u64 frames = 0;       // played frames, for GetPosition
    int channels = 2, rate = kRate, bits = 16;
    bool is_float = false;
    std::atomic<u32> state{1};  // 1 stopped, 2 paused, 3 playing
    u64 callback = 0, context = 0;
    u32 capacity = 0;
    i16 level = 0;
    bool mute = false;
    std::atomic<bool> destroyed{false}, in_callback{false};

    Sound(int k) : kind(k) { std::copy(tables, tables + kInterfaces, itf); }
    static Sound* from(void* self, int i) { return (Sound*)((u8*)self - offsetof(Sound, itf) - i * 8); }
};
#pragma GCC diagnostic ignored "-Winvalid-offsetof"

static std::mutex list_lock;
static std::vector<std::shared_ptr<Sound>> players;
static SDL_AudioDeviceID device;
static std::atomic<float> master{1}, peak{0};
static std::atomic<bool> paused{false};
static FILE* record;
static u32 recorded;
static u32 mixer_thread;

static bool pull(Sound& s, bool& finished) {  // one input frame into `next`
    if (s.queue.empty()) return false;
    Buffer& b = s.queue.front();
    int width = s.bits / 8, frame = width * s.channels;
    const u8* p = b.data + s.at;
    for (int c = 0; c < 2; c++) {
        const u8* q = p + (c < s.channels ? c : 0) * width;
        s.next[c] = s.is_float ? *(float*)q : s.bits == 16 ? *(i16*)q / 32768.0f : s.bits == 8 ? (*q - 128) / 128.0f : *(i32*)q / 2147483648.0f;
    }
    s.at += frame;
    s.frames++;
    if (s.at + frame > b.size) {
        s.queue.pop_front();
        s.at = 0;
        s.played++;
        finished = true;
    }
    return true;
}

static void call_back(const std::shared_ptr<Sound>& s) {
    if (!s->callback) return;
    s->in_callback = true;
    if (!s->destroyed) guest_call(s->callback, &s->itf[kSimpleQueue], s->context);
    s->in_callback = false;
}

static void mix(const std::shared_ptr<Sound>& p, float* out) {
    Sound& s = *p;
    std::unique_lock l(s.lock);
    float gain = s.mute || s.level <= -9600 ? 0 : powf(10, s.level / 2000.0f);
    double step = (double)s.rate / kRate;
    for (int i = 0; i < kBlock; i++) {
        s.phase += step;
        while (s.phase >= 1) {
            bool finished = false;
            s.last[0] = s.next[0], s.last[1] = s.next[1];
            if (!pull(s, finished)) {
                s.next[0] = s.next[1] = 0;
                s.phase = 0;
                return;
            }
            s.phase -= 1;
            if (finished) {
                l.unlock();
                call_back(p);
                l.lock();
                if (s.destroyed || s.state != 3) return;
            }
        }
        float f = (float)s.phase;
        out[i * 2] += (s.last[0] + (s.next[0] - s.last[0]) * f) * gain;
        out[i * 2 + 1] += (s.last[1] + (s.next[1] - s.last[1]) * f) * gain;
    }
}

static void mixer() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    mixer_thread = GetCurrentThreadId();
    double clock = seconds();
    std::vector<std::shared_ptr<Sound>> now;
    for (;;) {
        // About 30 ms wait in the queue of the device. Without a device time still has to pass.
        bool full = device ? SDL_GetQueuedAudioSize(device) > kRate * 8 * 30 / 1000 : seconds() < clock;
        if (full || paused) {
            sleep_ns(2000000);
            if (paused) clock = seconds();
            continue;
        }
        clock = std::max(clock + (double)kBlock / kRate, seconds() - 0.1);
        float out[kBlock * 2] = {};
        {
            std::lock_guard l(list_lock);
            now = players;
        }
        for (auto& p : now)
            if (p->state == 3 && !p->destroyed) mix(p, out);
        float top = peak, volume = master;
        for (float& x : out) {
            top = std::max(top, fabsf(x));
            x = std::clamp(x * volume, -1.0f, 1.0f);
        }
        peak = top;
        if (record) recorded += (u32)fwrite(out, 1, sizeof out, record);
        if (device) SDL_QueueAudio(device, out, sizeof out);
    }
}

float audio_level() { return peak.exchange(0); }
void audio_set_volume(float v) { master = v; }
void audio_pause(bool p) { paused = p; }

bool audio_record(const wchar_t* path) {
    record = _wfopen(path, L"wb");
    if (record) fseek(record, 44, SEEK_SET);
    return record;
}
void audio_finish_record() {
    if (!record) return;
    FILE* f = std::exchange(record, nullptr);
    Sleep(20);
    u32 head[11] = {0x46464952, recorded + 36, 0x45564157, 0x20746d66, 16, 3 | 2 << 16, kRate, kRate * 8, 8 | 32 << 16, 0x61746164, recorded};
    fseek(f, 0, SEEK_SET);
    fwrite(head, 1, sizeof head, f);
    fclose(f);
}

static void destroy(Sound* s) {
    s->destroyed = true;
    std::shared_ptr<Sound> keep;
    {
        std::lock_guard l(list_lock);
        for (size_t i = 0; i < players.size(); i++)
            if (players[i].get() == s) {
                keep = players[i];
                players.erase(players.begin() + (i64)i);
                break;
            }
    }
    if (!keep) return;  // engines and output mixes live as long as the program
    {
        std::lock_guard l(s->lock);  // the mixer has finished reading the buffers of the game
        s->queue.clear();
    }
    // As on the phone, the callback has ended when Destroy returns.
    for (int i = 0; i < 500 && s->in_callback && GetCurrentThreadId() != mixer_thread; i++) Sleep(1);
}

struct PcmFormat { u32 type, channels, rate, bits, container, mask, endian, representation; };

static u32 create_player(void*, void** out, u64** source, void*, u32, void*, void*) {
    auto* locator = (u32*)source[0];
    auto* f = (PcmFormat*)source[1];
    if ((locator[0] != 0x800007BD && locator[0] != 6) || (f->type != 2 && f->type != 4)) {
        logf("OpenSL ES: data source %x is not supported", locator[0]);
        return kUnsupported;
    }
    auto s = std::make_shared<Sound>(3);
    s->capacity = locator[1];
    s->channels = (int)f->channels;
    s->rate = (int)(f->rate / 1000);
    s->bits = (int)f->container;
    s->is_float = f->type == 4 && f->representation == 3;
    logf("sound player: %d Hz, %d channels, %d bits, %d buffers", s->rate, s->channels, s->bits, (int)s->capacity);
    std::lock_guard l(list_lock);
    players.push_back(s);
    *out = &s->object;
    return kSuccess;
}

template <class R, class... A> static u64 fn(R (*f)(A...)) { return bind("OpenSL ES", f); }
static u64 unsupported() { return fn(+[] { return (u32)kUnsupported; }); }

static void* interface_ids[kInterfaces];

static u32 enqueue(void* self, const u8* data, u32 size) {
    Sound* s = Sound::from(self, kSimpleQueue);
    std::lock_guard l(s->lock);
    if (s->queue.size() >= s->capacity) return kBufferInsufficient;
    s->queue.push_back({data, size});
    return kSuccess;
}

static u32 set_play_state(void* self, u32 state) {
    Sound* s = Sound::from(self, kPlay);
    std::lock_guard l(s->lock);
    s->state = state;
    if (state == 1) s->frames = 0, s->at = 0;
    return kSuccess;
}

void init_audio() {
    static u64 ids[kInterfaces][2];
    static const char* const names[] = {"SL_IID_ANDROIDSIMPLEBUFFERQUEUE", "SL_IID_BUFFERQUEUE", "SL_IID_ENGINE", "SL_IID_METADATAEXTRACTION",
                                        "SL_IID_PLAY", "SL_IID_PREFETCHSTATUS", "SL_IID_SEEK", "SL_IID_VOLUME"};
    for (int i = 0; i < kInterfaces; i++) {
        interface_ids[i] = ids[i];
        make_data(names[i], &interface_ids[i]);
        tables[i] = new u64[16];
        std::fill_n(tables[i], 16, unsupported());
    }
    u64 ok = fn(+[] { return (u32)kSuccess; });
    object_table = new u64[10];
    std::fill_n(object_table, 10, ok);
    object_table[2] = fn(+[](void*, u32* state) { *state = 2; return (u32)kSuccess; });
    object_table[3] = fn(+[](void* self, void* id, void** out) -> u32 {
        Sound* s = (Sound*)self;
        for (int i = 0; i < kInterfaces; i++) {
            if (interface_ids[i] != id) continue;
            if ((i == kEngine) != (s->kind == 1) || s->kind == 2 || i == kPrefetch || i == kMetadata) break;
            *out = &s->itf[i == kQueue ? (int)kSimpleQueue : i];
            return kSuccess;
        }
        return kUnsupported;
    });
    object_table[6] = fn(+[](void* self) { destroy((Sound*)self); });

    tables[kEngine][2] = fn(create_player);
    tables[kEngine][7] = fn(+[](void*, void** out) { *out = new Sound(2); return (u32)kSuccess; });

    u64* q = tables[kSimpleQueue];
    q[0] = fn(enqueue);
    q[1] = fn(+[](void* self) { Sound* s = Sound::from(self, kSimpleQueue); std::lock_guard l(s->lock); s->queue.clear(); s->at = 0; return (u32)kSuccess; });
    q[2] = fn(+[](void* self, u32* out) { Sound* s = Sound::from(self, kSimpleQueue); std::lock_guard l(s->lock); out[0] = (u32)s->queue.size(); out[1] = s->played; return (u32)kSuccess; });
    q[3] = fn(+[](void* self, u64 f, u64 context) { Sound* s = Sound::from(self, kSimpleQueue); s->context = context; s->callback = f; return (u32)kSuccess; });

    u64* p = tables[kPlay];
    p[0] = fn(set_play_state);
    p[1] = fn(+[](void* self, u32* state) { *state = Sound::from(self, kPlay)->state; return (u32)kSuccess; });
    p[2] = fn(+[](void*, u32* ms) { *ms = ~0u; return (u32)kSuccess; });
    p[3] = fn(+[](void* self, u32* ms) { Sound* s = Sound::from(self, kPlay); *ms = (u32)(s->frames * 1000 / s->rate); return (u32)kSuccess; });
    for (int i = 4; i < 12; i++) p[i] = ok;  // callbacks for the play position: the game sets none

    u64* v = tables[kVolume];
    v[0] = fn(+[](void* self, i32 level) { Sound::from(self, kVolume)->level = (i16)level; return (u32)kSuccess; });
    v[1] = fn(+[](void* self, i16* level) { *level = Sound::from(self, kVolume)->level; return (u32)kSuccess; });
    v[2] = fn(+[](void*, i16* level) { *level = 0; return (u32)kSuccess; });
    v[3] = fn(+[](void* self, u32 mute) { Sound::from(self, kVolume)->mute = mute; return (u32)kSuccess; });
    v[4] = fn(+[](void* self, u32* mute) { *mute = Sound::from(self, kVolume)->mute; return (u32)kSuccess; });

    bind("slCreateEngine", +[](void** out) { *out = new Sound(1); return (u32)kSuccess; });

    SDL_AudioSpec want{};
    want.freq = kRate;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 480;
    device = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (device) SDL_PauseAudioDevice(device, 0);
    else logf("no sound device: %s", SDL_GetError());
    std::thread(mixer).detach();
}
