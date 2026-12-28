#include "profile.h"

#include <windows.h>
#include <mimalloc.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <set>
#include <thread>
#include <unordered_map>

#include "guest.h"
#include "host.h"
#include "tables.h"

std::string memory_report(bool details) {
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
    if (!details) return r;
    r += table_report();
    // What the game thread holds, by the size of the pieces.
    struct Pieces { u64 used = 0, count = 0; };
    static std::map<u64, Pieces> pieces;
    pieces.clear();
    mi_heap_visit_blocks(mi_heap_get_default(), false, [](const mi_heap_t*, const mi_heap_area_t* a, void*, size_t, void*) {
        pieces[a->block_size].used += a->used * a->block_size;
        pieces[a->block_size].count += a->used;
        return true;
    }, nullptr);
    std::vector<std::pair<u64, u64>> by_use;
    u64 used = 0;
    for (auto& [size, p] : pieces) by_use.push_back({p.used, size}), used += p.used;
    std::sort(by_use.rbegin(), by_use.rend());
    r += "  the game thread uses " + std::to_string(used >> 20) + " MB:\n";
    for (size_t i = 0; i < 12 && i < by_use.size(); i++) {
        snprintf(b, sizeof b, "  %5d MB in %8llu pieces of %llu\n", (int)(by_use[i].first >> 20), (unsigned long long)pieces[by_use[i].second].count, (unsigned long long)by_use[i].second);
        r += b;
    }
    // By the class, for objects that begin with a table of virtual functions.
    static std::map<u64, Pieces> objects;
    objects.clear();
    mi_heap_visit_blocks(mi_heap_get_default(), true, [](const mi_heap_t*, const mi_heap_area_t*, void* block, size_t size, void*) {
        if (block && size >= 16)
            if (u64 table = *(u64*)block; table - game.base < game.end - game.base && !(table & 7)) objects[table].used += size, objects[table].count++;
        return true;
    }, nullptr);
    std::vector<std::pair<u64, u64>> by_class;
    for (auto& [table, p] : objects) by_class.push_back({p.used, table});
    std::sort(by_class.rbegin(), by_class.rend());
    for (size_t i = 0; i < 25 && i < by_class.size(); i++) {
        u64 table = by_class[i].second, type = *(u64*)(table - 8);
        bool known = type - game.base < game.end - game.base;
        snprintf(b, sizeof b, "  %5d MB in %8llu of %s\n", (int)(by_class[i].first >> 20), (unsigned long long)objects[table].count, known ? (char*)*(u64*)(type + 8) : "?");
        r += b;
    }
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
static std::vector<u64> samples;
static std::vector<std::pair<size_t, double>> frame_ends;  // the first sample after it, and its work

static std::vector<float> work_times, frame_times;
void note_frame(double work, double whole) {
    if (running) frame_ends.push_back({samples.size(), work});
    if (work_times.size() == 1 << 17) return;
    work_times.push_back((float)work * 1000);
    frame_times.push_back((float)whole * 1000);
}

std::string frame_report() {
    auto line = [](const char* name, std::vector<float>& t) {
        std::sort(t.begin(), t.end());
        double sum = 0;
        for (float x : t) sum += x;
        size_t n = t.size();
        auto part = [&](double p) { return n ? t[std::min(n - 1, (size_t)((double)n * p))] : 0; };
        char b[200];
        snprintf(b, sizeof b, "%s: average %.2f ms, 95%% within %.2f, 99%% within %.2f, longest %.1f\n", name, sum / (double)std::max<size_t>(1, n), part(0.95), part(0.99), part(1));
        t.clear();
        return std::string(b);
    };
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    static double last_cpu, last_time;
    double cpu = (double)(((u64)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((u64)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e7, now = seconds();
    char head[120];
    snprintf(head, sizeof head, "%d frames in %.1f s, processor %.0f%% of one core\n", (int)frame_times.size(), now - last_time, 100 * (cpu - last_cpu) / (now - last_time));
    last_cpu = cpu;
    last_time = now;
    return head + line("work ", work_times) + line("frame", frame_times);
}

// The function of a system library that a DLL exports nearest before an address.
static std::string exported(u64 module, u64 address) {
    auto& dir = ((IMAGE_NT_HEADERS*)(module + ((IMAGE_DOS_HEADER*)module)->e_lfanew))->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.Size) return "";
    auto* e = (IMAGE_EXPORT_DIRECTORY*)(module + dir.VirtualAddress);
    auto* names = (u32*)(module + e->AddressOfNames);
    auto* functions = (u32*)(module + e->AddressOfFunctions);
    auto* numbers = (u16*)(module + e->AddressOfNameOrdinals);
    u32 best = 0;
    const char* name = "";
    for (u32 i = 0; i < e->NumberOfNames; i++)
        if (u32 at = functions[numbers[i]]; at <= address - module && at > best) best = at, name = (char*)(module + names[i]);
    char b[300];
    snprintf(b, sizeof b, "%s+%x", name, (u32)(address - module) - best);
    return b;
}

static std::thread sampler;
static std::vector<std::vector<u64>> callers;  // return addresses in game code for each sample
static std::vector<u64> origins;  // where our program called Windows
static Cpu* target;
static const u64 exe = (u64)GetModuleHandleW(nullptr), exe_end = exe + 0x1000 + ((IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew))->OptionalHeader.SizeOfCode;  // the code comes first

void profile_start() {
    HANDLE thread;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    target = &cpu();
    frame_ends.clear();
    samples.clear();
    samples.reserve(1 << 20);
    callers.clear();
    callers.reserve(1 << 20);
    origins.clear();
    origins.reserve(1 << 20);
    running = true;
    sampler = std::thread([thread] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        CONTEXT c{};
        c.ContextFlags = CONTEXT_CONTROL;
        while (running) {
            Sleep(1);
            SuspendThread(thread);
            u64 found[64];
            int n = 0;
            bool ok = GetThreadContext(thread, &c) && samples.size() < samples.capacity();
            // Of the last block that ended: the current one keeps some registers for itself.
            u64 low = (u64)target->stack, high = low + target->stack_size, fp = target->jit->GetRegister(29);
            for (; ok && n < 64 && fp > low && fp < high - 16 && !(fp & 7); fp = *(u64*)fp) {
                found[n++] = *(u64*)(fp + 8);
                if (*(u64*)fp <= fp) break;
            }
            // In a function of Windows: the newest address of our program on the stack is most likely who called it.
            u64 from = 0;
            if (ok && (c.Rip < exe || c.Rip >= exe_end) && c.Rip - (u64)target->jit->CodeStart() >= target->jit->CodeSize())
                for (u64* s = (u64*)c.Rsp; !from && s < (u64*)c.Rsp + 4096; s++)
                    if (*s >= exe && *s < exe_end) from = *s;
            ResumeThread(thread);
            if (!ok) continue;
            origins.push_back(from);
            samples.push_back(c.Rip);
            callers.emplace_back(found, found + n);
        }
        CloseHandle(thread);
    });
}

void profile_stop(const std::wstring& report, const std::string& under) {
    running = false;
    sampler.join();
    auto blocks = target->jit->TranslatedBlocks();
    std::sort(blocks.begin(), blocks.end(), [](auto& a, auto& b) { return a.host < b.host; });
    std::map<std::string, int> guest, host, others, system, inclusive;
    std::map<u64, std::string> known;
    auto function = [&](u64 a) -> const std::string& {
        std::string& name = known[a];
        if (name.empty()) {
            name = describe(a);
            name = name.substr(0, name.rfind('+')).substr(name.starts_with("libgame+") && name.find(' ') != name.npos ? name.find(' ') + 1 : 0);
        }
        return name;
    };
    if (!under.empty()) {
        size_t kept = 0, frame = 0;
        double slow = atof(under.c_str()) / 1000;
        for (size_t i = 0; i < samples.size(); i++) {
            while (frame < frame_ends.size() && frame_ends[frame].first <= i) frame++;
            bool wanted = slow > 0 ? frame < frame_ends.size() && frame_ends[frame].second >= slow
                                   : std::any_of(callers[i].begin(), callers[i].end(), [&](u64 a) { return function(a - 4).find(under) != std::string::npos; });
            if (!wanted) continue;
            samples[kept] = samples[i], origins[kept] = origins[i], std::swap(callers[kept], callers[i]);
            kept++;
        }
        samples.resize(kept), origins.resize(kept), callers.resize(kept);
    }
    size_t in_guest = 0, in_exe = 0, size = 0;
    for (auto& b : blocks) size += b.size;
    for (u64 rip : samples) {
        auto i = std::upper_bound(blocks.begin(), blocks.end(), rip, [](u64 a, auto& b) { return a < (u64)b.host; });
        if (i != blocks.begin() && rip < (u64)(i - 1)->host + (i - 1)->size) {
            in_guest++;
            guest[function((i - 1)->guest)]++;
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
            n = n.substr(n.rfind('\\') + 1);
            others[n]++;
            if (m.Type == MEM_IMAGE) system[n + " " + exported((u64)m.AllocationBase, rip)]++;
        }
    }
    std::map<std::string, int> windows;
    for (u64 from : origins) {
        char b[32];
        snprintf(b, sizeof b, "exe+%llx", (unsigned long long)(from - exe));
        if (from) windows[b]++;
    }
    for (auto& c : callers) {
        std::set<std::string> once;
        for (u64 a : c) once.insert(function(a - 4));
        for (auto& name : once) inclusive[name]++;
    }
    // Every sample with its callers, the outermost one first, for tools/tree.py.
    FILE* f = _wfopen((report.substr(0, report.rfind(L'.')) + L"-stacks.txt").c_str(), L"wb");
    for (size_t i = 0; f && i < samples.size(); i++) {
        std::string line;
        for (size_t k = callers[i].size(); k--;) line += function(callers[i][k] - 4) + ";";
        u64 from = origins[i] ? origins[i] : samples[i] >= exe && samples[i] < exe_end ? samples[i] : 0;
        fprintf(f, "%s", line.c_str());
        from ? fprintf(f, "exe+%llx\n", (unsigned long long)(from - exe)) : fprintf(f, "\n");
    }
    if (f) fclose(f);
    f = _wfopen(report.c_str(), L"wb");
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
    print("functions of Windows", system, 30);
    print("game functions", guest, 80);
    print("with everything they call", inclusive, 150);
    print("addresses in exvius.exe", host, 100000);
    print("calls of Windows", windows, 100000);
    fclose(f);
}
