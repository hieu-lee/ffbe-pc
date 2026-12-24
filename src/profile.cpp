#include "profile.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <thread>
#include <unordered_map>

#include "guest.h"
#include "host.h"

std::string memory_report() {
    u64 code = 0, heap = 0, image = 0, mapped = 0;
    MEMORY_BASIC_INFORMATION m;
    std::map<u64, u64> areas;  // private memory by allocation
    for (u8* p = nullptr; VirtualQuery(p, &m, sizeof m); p = (u8*)m.BaseAddress + m.RegionSize) {
        if (m.State != MEM_COMMIT) continue;
        if (m.Type == MEM_IMAGE) image += m.RegionSize;
        else if (m.Type == MEM_MAPPED) mapped += m.RegionSize;
        else (m.Protect & 0xf0 ? code : heap) += m.RegionSize, areas[(u64)m.AllocationBase] += m.RegionSize;
    }
    PROCESS_MEMORY_COUNTERS_EX c{};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&c, sizeof c);
    char b[400];
    snprintf(b, sizeof b, "in RAM %d MB (peak %d), private %d MB; committed: translated code %d, heap and driver %d, files %d, programs %d\n", (int)(c.WorkingSetSize >> 20),
             (int)(c.PeakWorkingSetSize >> 20), (int)(c.PrivateUsage >> 20), (int)(code >> 20), (int)(heap >> 20), (int)(mapped >> 20), (int)(image >> 20));
    std::string r = b;
    std::vector<std::pair<u64, u64>> largest;
    for (auto& [base, size] : areas) largest.push_back({size, base});
    std::sort(largest.rbegin(), largest.rend());
    for (size_t i = 0; i < 12 && i < largest.size(); i++) {
        snprintf(b, sizeof b, "  %5d MB at %llx\n", (int)(largest[i].first >> 20), (unsigned long long)largest[i].second);
        r += b;
    }
    return r;
}

static std::atomic<bool> running;
static std::thread sampler;
static std::vector<u64> samples;
static Cpu* target;

void profile_start() {
    HANDLE thread;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    target = &cpu();
    samples.clear();
    samples.reserve(1 << 20);
    running = true;
    sampler = std::thread([thread] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        CONTEXT c{};
        c.ContextFlags = CONTEXT_CONTROL;
        while (running) {
            Sleep(1);
            SuspendThread(thread);
            if (GetThreadContext(thread, &c) && samples.size() < samples.capacity()) samples.push_back(c.Rip);
            ResumeThread(thread);
        }
        CloseHandle(thread);
    });
}

void profile_stop(const std::wstring& report) {
    running = false;
    sampler.join();
    auto blocks = target->jit->TranslatedBlocks();
    std::sort(blocks.begin(), blocks.end(), [](auto& a, auto& b) { return a.host < b.host; });
    u64 exe = (u64)GetModuleHandleW(nullptr), exe_end = exe + ((IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew))->OptionalHeader.SizeOfImage;
    std::map<std::string, int> guest, host, others;
    size_t in_guest = 0, in_exe = 0, size = 0;
    for (auto& b : blocks) size += b.size;
    for (u64 rip : samples) {
        auto i = std::upper_bound(blocks.begin(), blocks.end(), rip, [](u64 a, auto& b) { return a < (u64)b.host; });
        if (i != blocks.begin() && rip < (u64)(i - 1)->host + (i - 1)->size) {
            in_guest++;
            std::string name = describe((i - 1)->guest);
            guest[name.substr(0, name.rfind('+'))
                      .substr(name.starts_with("libgame+") && name.find(' ') != name.npos ? name.find(' ') + 1 : 0)]++;
        } else if (rip >= exe && rip < exe_end) {
            in_exe++;
            char b[32];
            snprintf(b, sizeof b, "exe+%llx", (unsigned long long)(rip - exe));
            host[b]++;
        } else {
            MEMORY_BASIC_INFORMATION m{};
            VirtualQuery((void*)rip, &m, sizeof m);
            wchar_t name[MAX_PATH] = L"translated code, dispatcher";
            if (m.Type == MEM_IMAGE) GetModuleFileNameW((HMODULE)m.AllocationBase, name, MAX_PATH);
            std::string n = narrow(name);
            others[n.substr(n.rfind('\\') + 1)]++;
        }
    }
    FILE* f = _wfopen(report.c_str(), L"wb");
    double n = std::max<double>(1, (double)samples.size()) / 100;
    fprintf(f, "%d samples: %.1f%% game code, %.1f%% exvius.exe\n%d blocks, %d KB of translated code\n", (int)samples.size(), in_guest / n, in_exe / n,
            (int)blocks.size(), (int)(size / 1024));
    auto print = [&](const char* title, std::map<std::string, int>& m, size_t max) {
        std::vector<std::pair<int, std::string>> v;
        for (auto& [k, c] : m) v.push_back({c, k});
        std::sort(v.rbegin(), v.rend());
        fprintf(f, "\n%s\n", title);
        for (size_t i = 0; i < v.size() && i < max; i++) fprintf(f, "%6.2f%% %s\n", v[i].first / n, v[i].second.c_str());
    };
    print("modules", others, 20);
    print("game functions", guest, 80);
    print("addresses in exvius.exe", host, 100000);
    fclose(f);
}
