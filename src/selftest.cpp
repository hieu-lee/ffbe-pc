#include "selftest.h"

#include <cmath>
#include <cstring>
#include <random>

#include "faster.h"
#include "guest.h"
#include "host.h"
#include "jni.h"

static int failures;
static void check(bool ok, const char* what) {
    logf("%s %s", ok ? "ok    " : "FAILED", what);
    failures += !ok;
}

// The original and the native version of each function get the same input.
static void compare_faster_functions() {
    struct Text {
        alignas(8) u8 bytes[24];
        explicit Text(std::string_view s) { set_string(bytes, s); }
    };
    std::mt19937 random(1);
    auto pick = [&](u32 n) { return random() % n; };
    auto of = [](const char* part, size_t n = 0) {  // both versions of the n-th function with that text in its name
        for (auto& f : faster_functions())
            if (strstr(f.symbol, part) && !n--) return std::pair{original(f), f.address};
        die("no function %s", part);
    };

    std::vector<std::string> numbers = {"", " ", "0", "-0", "+7", "-", "+", "--1", "12", " \t\n12", "12 ", "12abc", "abc", "0x1f", "1.9", "1e3", "007", "1,234", "2147483647", "2147483648",
        "-2147483648", "-2147483649", "4294967295", "4294967296", "-1", "-65535", "-65536", "65535", "65536", "32767", "32768", "-32768", "-32769", "9223372036854775807", "9223372036854775808",
        "-9223372036854775808", "-9223372036854775809", "18446744073709551615", "18446744073709551616", "-18446744073709551615", "99999999999999999999999999999999999999999999999",
        "000000000000000000000000000000000000000000000000012", std::string("1\0002", 3), std::string("\0001", 2), "1:2", "@"};
    for (int i = 0; i < 300; i++) {
        std::string s;
        for (int n = pick(12); n; n--) s += "0123456789 -+a."[pick(15)];
        numbers.push_back(s);
    }
    std::string wrong;
    for (auto& f : faster_functions()) {
        bool text = strstr(f.symbol, "StrToIntEPKc");
        if (!text && !strstr(f.symbol, "StrTo") && !strstr(f.symbol, "toNumber")) continue;
        for (auto& s : numbers) {
            Text t(s);
            const void* argument = text ? (const void*)s.c_str() : t.bytes;
            u64 a = guest_call(original(f), argument), b = guest_call(f.address, argument);
            if (a != b) wrong += std::string(f.symbol + 17, 12) + " of '" + s + "' is " + std::to_string((i64)a) + ", not " + std::to_string((i64)b) + "; ";
        }
    }
    check(wrong.empty(), ("text to integers " + wrong).c_str());

    auto [frame, fast_frame] = of("compDmgFrame");
    std::vector<std::string> frames = {"", " ", ":", "::5", "12", "12:30", "3:10:7", ":4:1", "x:1", " :1", "-4:9", "12:99"};
    int bad = 0;
    for (auto& a : frames)
        for (auto& b : frames) {
            Text x(a), y(b);
            u64 p = guest_call(frame, x.bytes, y.bytes), q = guest_call(fast_frame, x.bytes, y.bytes);
            if ((u32)p != (u32)q) logf("%s < %s: %d, not %d", a.c_str(), b.c_str(), (int)p, (int)q), bad++;
        }
    check(!bad, "order of damage frames");

    std::vector<std::string> texts;
    auto json = [&](auto& json, int depth) -> std::string {
        auto space = [&] { return pick(8) ? "" : std::string(1, " \t\r\n"[pick(4)]); };
        auto quoted = [&] {
            static const char* const parts[] = {"a", "Zq", "7", "key", "\\n", "\\\"", "\\\\", "\\/", "\\u0041", "\\u00e9", "\\u3042", "\\ud83d\\ude00", "\xe3\x81\x82", "\xc3\xa9", "\xf0\x9f\x98\x80", "0123456789abcdef", " ", ":", ","};
            std::string s = "\"";
            for (int n = pick(5); n; n--) s += parts[pick(std::size(parts))];
            return s + "\"";
        };
        static const char* const plain[] = {"null", "true", "false", "0", "-1", "12345", "1.5", "-2.25e3", "123456789012345678", "1e400", "-0", "0.1"};
        u32 kind = pick(depth ? 5 : 2);
        std::string r;
        if (kind < 2) return space() + (kind ? plain[pick(std::size(plain))] : quoted()) + space();
        int n = pick(12);
        for (int i = 0; i < n; i++) r += (i ? "," : "") + (kind == 2 ? "" : space() + quoted() + space() + ":") + json(json, depth - 1);
        return space() + (kind == 2 ? "[" + r + "]" : "{" + r + "}") + space();
    };
    for (int i = 0; i < 1500; i++) {
        std::string s = json(json, 1 + i % 4);
        if (i % 3 == 1 && !s.empty()) s.resize(pick((u32)s.size()));  // cut off
        if (i % 3 == 2 && !s.empty()) s[pick((u32)s.size())] = "\"\\{}[],:u0\n\x01 "[pick(14)];
        texts.push_back(s);
    }
    texts.insert(texts.end(), {"\b\f\x1f\x7f\x80\xc3\xa9\xf0\x9f\x98\x80", "\xf0\x9f", "\xe3\x81", "", " ", "null", "{}", "nul", "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"", "\"\\u12", "\"\\x\"", "1.2.3", "-", "{\"a\":1,\"a\":[2]}", "[1,]", "{\"a\"1}", "\n\n\n{\n\"a\"\n:\n?"});
    for (int which = 0; which < 2; which++) {
        auto [parse, fast_parse] = of("8picojson5parse", which);
        auto [destroy, fast_destroy] = of("valueD2Ev");
        auto [text_of, fast_text_of] = of("to_str");
        wrong.clear();
        for (auto& s : texts) {
            const char *first = s.data(), *last = first + s.size();
            alignas(8) u8 values[2][16] = {};
            Text errors[2] = {Text(""), Text("")}, out[2] = {Text(""), Text("")};
            u64 ends[2];
            for (int fast = 0; fast < 2; fast++) {
                ends[fast] = guest_call(fast ? fast_parse : parse, values[fast], &first, &last, errors[fast].bytes);
                cpu().r[8] = (u64)out[fast].bytes;
                guest_call(fast ? fast_text_of : text_of, values[fast]);
            }
            if (ends[0] != ends[1] || json_text(values[0]) != json_text(values[1]) || string_at(errors[0].bytes) != string_at(errors[1].bytes) || string_at(out[0].bytes) != string_at(out[1].bytes))
                if (wrong.size() < 1000) wrong += "\n" + s + "\n  original " + json_text(values[0]) + " " + string_at(errors[0].bytes) + "\n  native   " + json_text(values[1]) + " " + string_at(errors[1].bytes);
            // Each version frees what the other one has made.
            guest_call(fast_destroy, values[0]);
            guest_call(destroy, values[1]);
        }
        check(wrong.empty(), ("JSON " + wrong).c_str());
    }

    auto [read, fast_read] = of("read_string");
    wrong.clear();
    for (auto& s : texts) {
        Text text(s);
        size_t at = s.find('"') == s.npos ? 0 : s.find('"');
        struct { void* text; u64 at; } reader[2] = {{text.bytes, at}, {text.bytes, at}};
        Text out[2] = {Text("before "), Text("before ")};
        u64 ok[2];
        for (int fast = 0; fast < 2; fast++) ok[fast] = guest_call(fast ? fast_read : read, &reader[fast], out[fast].bytes) & 1;
        if (ok[0] != ok[1] || (ok[0] && reader[0].at != reader[1].at) || string_at(out[0].bytes) != string_at(out[1].bytes))
            wrong += "\n" + s + "\n  original " + string_at(out[0].bytes) + "\n  native   " + string_at(out[1].bytes);
    }
    check(wrong.empty(), ("strings of the server " + wrong).c_str());

    auto [write, fast_write] = of("write_string");
    auto [find, fast_find] = of("member_of");
    auto [copy, fast_copy] = of("copy_values");
    auto [free_value, fast_free] = of("destroy_value");
    const u64 parse = game.base + 0x4039ee4;  // bool parse(const std::string&, Value*)
    wrong.clear();
    int trees = 0;
    for (auto& s : texts) {
        Text text(s);
        std::string some = s.size() > 40 ? s.substr(pick((u32)s.size() - 30), pick(30)) : s;
        Text part(some), out[2] = {Text("before "), Text("before ")};
        guest_call(write, part.bytes, out[0].bytes);
        guest_call(fast_write, part.bytes, out[1].bytes);
        if (string_at(out[0].bytes) != string_at(out[1].bytes)) wrong += "\n" + some + "\n  original " + string_at(out[0].bytes) + "\n  native   " + string_at(out[1].bytes);

        struct Value { alignas(8) u8 bytes[0x58]; } value = {}, other = {};
        if (!(guest_call(parse, text.bytes, value.bytes) & 1)) continue;
        guest_call(parse, text.bytes, other.bytes);
        trees++;
        for (const char* name : {"key", "a name longer than the short ones", "key"}) {  // new members, then an old one
            Text t(name);
            u64 at = guest_call(find, value.bytes, t.bytes), fast_at = guest_call(fast_find, other.bytes, t.bytes);
            if (guest_call(fast_find, value.bytes, t.bytes) != at || guest_call(find, other.bytes, t.bytes) != fast_at) wrong += "\n" + s + ": a member is found twice";
        }
        if (server_json_text(&value) != server_json_text(&other)) wrong += "\n" + s + "\n  original " + server_json_text(&value) + "\n  native   " + server_json_text(&other);
        guest_call(free_value, &other);
        Value* lists[2][3] = {};
        guest_call(copy, lists[0], &value, &value + 1, 1);
        guest_call(fast_copy, lists[1], &value, &value + 1, 1);
        std::string before = server_json_text(&value);
        guest_call(fast_free, &value);
        for (auto& l : lists)
            if (server_json_text(l[0]) != before) wrong += "\n" + s + "\n  original " + before + "\n  copy     " + server_json_text(l[0]);
        guest_call(fast_free, lists[0][0]);
        guest_call(free_value, lists[1][0]);
    }
    check(wrong.empty() && trees > 400, ("values of the server " + wrong).c_str());

    // The table of an archive: seven columns, of which only folder and name are in the rows.
    std::string names(1, 0);
    std::vector<u32> cells;
    std::vector<std::string> paths = {"", "/", "a", "A/", "/a/b.png"};
    static const char* const parts[] = {"a", "B", "image/Unit", "\\x", "b.png", "B.PNG", "/a", "Effect_1", "a.b"};
    for (int i = 0; i < 300; i++) {
        std::string folder = pick(4) ? parts[pick(9)] + std::string(pick(2) ? "/" : "") + parts[pick(9)] : "", name = parts[pick(9)] + std::to_string(pick(60));
        for (auto* x : {&folder, &name}) {
            cells.push_back(x == &name || pick(20) ? __builtin_bswap32((u32)names.size()) : 0);  // some have no folder at all
            if (!cells.back()) folder.clear();
            names += *x + '\0';
        }
        cells.insert(cells.end(), {pick(1000), pick(1000)});
        paths.push_back((pick(2) ? "/" : "") + folder + (folder.empty() ? "" : pick(3) ? "/" : "\\") + name);
        paths.push_back(paths.back() + (pick(2) ? "x" : ""));
        if (pick(2)) for (char& c : paths.back()) c = (char)(pick(2) ? toupper(c) : tolower(c));
    }
    alignas(8) u8 columns[7][0x30] = {}, table[0x68] = {};
    columns[0][0x11] = columns[1][0x11] = 1;
    columns[1][0x12] = 4;
    *(const char**)(table + 0x38) = names.data();
    *(const u32**)(table + 0x48) = cells.data();
    *(u16*)(table + 0x58) = 7;
    *(u16*)(table + 0x5a) = 16;
    *(u32*)(table + 0x5c) = (u32)cells.size() / 4;
    *(void**)(table + 0x60) = columns;
    struct { void* table; int count; } archive = {table, (int)cells.size() / 4};
    auto [search, fast_search] = of("LinearSearch");
    wrong.clear();
    int hits = 0;
    for (int round = 0; round < 2; round++) {  // then another archive in the same memory
        for (auto& path : paths) {
            u64 infos[2][8] = {};
            u32 a = (u32)guest_call(search, &archive, infos[0], path.c_str()), b = (u32)guest_call(fast_search, &archive, infos[1], path.c_str());
            hits += (int)a;
            if (a != b || memcmp(infos[0], infos[1], sizeof infos[0])) wrong += "\n" + path;
        }
        for (size_t i = 4; i < 400; i += 4) std::swap(cells[i], cells[i + 796]), std::swap(cells[i + 1], cells[i + 797]);
        forget_archive(table);
    }
    check(wrong.empty() && hits > 300, ("files of an archive, found " + std::to_string(hits) + wrong).c_str());

    auto [locator, fast_locator] = of("transform_locator");
    bad = 0;
    for (int i = 0; i < 20000; i++) {
        auto real = [&](float most) { return ((float)pick(2000001) / 1000000 - 1) * most; };
        float parent[9], angles[3];
        for (float& x : parent) x = i % 4 ? real(2) : pick(3) ? 0 : 1;
        for (float& x : angles) x = i % 5 ? real(12) : (float)pick(5) * 1.5707963f;
        alignas(16) u8 contexts[2][0x100] = {};
        for (auto& c : contexts) {
            *(float**)(c + 0x88) = parent;
            *(float**)(c + 0xd8) = angles;
        }
        for (int at = 0xf0; at < 0xfc; at += 4) *(float*)(contexts[0] + at) = *(float*)(contexts[1] + at) = pick(9) ? real(3) : (float)pick(2);
        guest_call(locator, contexts[0]);
        guest_call(fast_locator, contexts[1]);
        bad += memcmp(contexts[0], contexts[1], sizeof contexts[0]) != 0;
    }
    check(!bad, ("matrices of particles, different: " + std::to_string(bad)).c_str());

    struct Event { u8 fields[0x28]; i32 area, dungeon, mission, rest; };
    std::vector<Event> events(200);
    std::vector<Event*> at;
    for (auto& e : events) e.area = (i32)pick(40), e.mission = (i32)pick(300), at.push_back(&e);
    struct { i64 count, room; Event** at; } items = {200, 200, at.data()};
    void* list[7] = {};
    list[6] = &items;
    bad = 0;
    for (int round = 0; round < 3; round++) {
        for (const char* name : {"16getMstWithAreaIdEi", "19getMstWithMissionIdEi"})
            for (items.count = 200; items.count >= 0; items.count -= 100)
                for (int id = -1; id < 310; id++) bad += guest_call(of(name).first, list, id) != guest_call(of(name).second, list, id);
        // The game reads the list again: as many events at the same addresses, but others. Only the call
        // tells the index, so the lookups before and after it see the same count.
        items.count = 200;
        for (const char* name : {"16getMstWithAreaIdEi", "19getMstWithMissionIdEi"}) guest_call(of(name).second, list, 1);
        for (auto& e : events) e.area = (i32)pick(40), e.mission = (i32)pick(300);
        i32 response[12] = {};
        response[9] = 1;  // goes on with the list, so the original does nothing
        guest_call(count_event_tables(), response);
    }
    check(!bad, "events of areas and quests");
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
    std::string wanted;
    read_file(path.substr(0, path.rfind(L'\\') + 1) + L"formulas.txt", wanted);
    std::vector<std::string> ours = lines_of((char*)call("formulas")), theirs = lines_of(wanted);
    check(ours.size() == theirs.size(), "as many results of the game's functions as tests/formulas.txt has");
    for (size_t i = 0; i < std::min(ours.size(), theirs.size()); i++) check(ours[i] == theirs[i], (ours[i] + ", without the port " + theirs[i]).c_str());
    compare_faster_functions();
    return !failures;
}
