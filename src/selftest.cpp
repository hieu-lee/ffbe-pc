#include "selftest.h"

#include <windows.h>
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

#include "android.h"
#include "faster.h"
#include "gl_queue.h"
#include "guest.h"
#include "host.h"
#include "insignia.h"
#include "jni.h"
#include "lazy.h"
#include "tables.h"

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

    wrong.clear();
    const u64 to_float = game_symbol("_ZN11CommonUtils10StrToFloatEPKc");
    int plain = 0;
    for (int i = 0; i < 5000; i++) {
        std::string s = i < 20 ? std::vector<std::string>{"0", "-0", "1", "-1.5", "0.1", "00.10", "16777217", "33554435", "0.000001", "123456789012345678901234567890", "3.4028236", "", "-", ".5", "5.", "1e3", " 1", "1 ", "+1", "1.2.3"}[i]
                               : (pick(2) ? "-" : "") + std::to_string(pick(3) ? pick(1000) : pick(1u << 31)) + (pick(3) ? "." + std::to_string(pick(1u << 30)).substr(0, 1 + pick(9)) : "");
        float x = 0;
        if (!plain_float(s, x)) continue;
        plain++;
        guest_call(to_float, s.c_str());
        if (float y = cpu().s(0); memcmp(&x, &y, 4)) wrong += s + "; ";
    }
    check(wrong.empty() && plain > 4900, ("text to fractions " + wrong).c_str());

    std::string monsters = monster_name("1800010601") + ", " + monster_name("1800010602") + ", " + monster_name("1") + ", " + monster_name("104028082");
    check(monsters == "Crazed Worshipper, Auhlsotho, , ゴールデンボム", ("monsters that the tables do not name: " + monsters).c_str());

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

    auto [split, fast_split] = of("split_text");
    wrong.clear();
    for (int i = 0; i < 6000; i++) {
        std::string s = i ? "" : "22:1500000152:2, 20:1209001390:100,20:1209001391:250 ";
        for (int n = i ? pick(40) : 0; n; n--) s += "0123456789,,,:: \t-a"[pick(19)];
        Text text(s);
        std::string parts[2];
        for (int fast = 0; fast < 2; fast++) {
            struct { u8 (*begin)[24], (*end)[24], (*limit)[24]; } list{};
            cpu().r[8] = (u64)&list;
            guest_call(fast ? fast_split : split, text.bytes, i % 2 ? ',' : ':', i % 3);
            for (auto* x = list.begin; x != list.end; x++) {
                std::string part = string_at(x);
                size_t from = part.find_first_not_of(" \t"), to = part.find_last_not_of(" \t");
                bool number = from != part.npos && part.find_first_not_of("0123456789", from) > to;
                parts[fast] += (number && !fast ? part.substr(from, to + 1 - from) : part) + "|";  // the only difference
            }
        }
        if (parts[0] != parts[1]) wrong += "\n'" + s + "' original " + parts[0] + " native " + parts[1];
    }
    check(wrong.empty(), ("lists with spaces around numbers " + wrong.substr(0, 1000)).c_str());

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
    const u64 parse = of("parse_server").first;  // bool parse(const std::string&, Value*)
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

    auto [read_value, fast_read_value] = of("parse_server");
    auto [lines, fast_lines] = of("write_lines");
    auto [compact, fast_compact] = of("write_compact");
    struct Value { i32 type = 0; bool boolean = false; double number = 0; u8 text[24] = {}; u64 lists[6] = {}; };
    static_assert(sizeof(Value) == 0x58);
    std::vector<std::string> values = texts;
    for (int depth : {63, 64, 65, 66}) values.push_back(std::string((size_t)depth, '[') + "1" + std::string((size_t)depth, ']'));
    values.insert(values.end(), {"1.25", "0.123456789", "-12.5e-3", "3e2", "1.", ".5", "-.5", "-", "1e", "1e+", "[0.1,0.7,123.456789012345,9007199254740993,1e22]", "{\"a\":1,}", "[1 2]", "true1", "{\"long name that needs memory\":\"and a text that needs some, too\"}"});
    wrong.clear();
    auto same_text = [&](const Value& v, const std::string& of_what) {
        i32 level = (i32)pick(3);
        Text out[4] = {Text("before "), Text("before "), Text(""), Text("")};
        guest_call(lines, &v, level, out[0].bytes), guest_call(fast_lines, &v, level, out[1].bytes);
        guest_call(compact, &v, ", ", ": ", out[2].bytes), guest_call(fast_compact, &v, ", ", ": ", out[3].bytes);
        for (int i = 0; i < 4; i += 2)
            if (string_at(out[i].bytes) != string_at(out[i + 1].bytes)) wrong += "\n" + of_what + "\n  original " + string_at(out[i].bytes) + "\n  native   " + string_at(out[i + 1].bytes);
    };
    auto [look, fast_look] = of("find_member");
    auto [text_of_value, fast_text_of_value] = of("text_of_value");
    auto [text_of_member, fast_text_of_member] = of("text_of_member");
    auto same_members = [&](const Value& v, const std::string& of_what) {
        for (std::string_view name : {"a", "key", "Zq", "7", "", "keykey", "0123456789abcdef", "long name that needs memory"}) {
            Text n(name), other("something else that is long"), out[2] = {Text(""), Text("")};
            if (guest_call(look, &v, n.bytes) != guest_call(fast_look, &v, n.bytes)) wrong += "\n" + of_what + ": another member";
            for (int fast = 0; fast < 2; fast++) cpu().r[8] = (u64)out[fast].bytes, guest_call(fast ? fast_text_of_member : text_of_member, &v, n.bytes, other.bytes);
            if (string_at(out[0].bytes) != string_at(out[1].bytes)) wrong += "\n" + of_what + "\n  original " + string_at(out[0].bytes) + "\n  native   " + string_at(out[1].bytes);
        }
        Text out[2] = {Text(""), Text("")};
        for (int fast = 0; fast < 2; fast++) cpu().r[8] = (u64)out[fast].bytes, guest_call(fast ? fast_text_of_value : text_of_value, &v);
        if (string_at(out[0].bytes) != string_at(out[1].bytes)) wrong += "\n" + of_what + "\n  original " + string_at(out[0].bytes) + "\n  native   " + string_at(out[1].bytes);
    };
    for (auto& s : values) {
        Text text(s);
        Value a, b;
        bool ok = guest_call(read_value, text.bytes, &a) & 1, fast_ok = guest_call(fast_read_value, text.bytes, &b) & 1;
        if (ok != fast_ok || (ok && server_json_text(&a) != server_json_text(&b))) wrong += "\n" + s + "\n  original " + server_json_text(&a) + "\n  native   " + server_json_text(&b);
        if (ok) same_text(a, s), same_text(b, s), same_members(a, s);
    }
    for (double x : {0.0, -0.5, 1.5, 1e18, 1e19, -1e19, -3.0, 2.0000001, 1 / 3.0, 100.25, 1e-9, (double)NAN}) {
        Value v;
        v.type = 2, v.number = x;
        same_text(v, std::to_string(x));
    }
    check(wrong.empty(), ("JSON of the server " + wrong.substr(0, 3000)).c_str());

    std::vector<u64> block(8192), again(8192);
    bad = 0;
    for (int i = 0; i < 200; i++) {
        for (size_t k = 0; k < block.size(); k++) block[k] = i % 4 == 0 ? random() : k >= 448 && pick(20) ? block[k - 448] : pick(3) ? 0 : pick(5);
        if (i == 1) std::fill(block.begin(), block.end(), 7);
        auto packed = pack_block(block.data(), block.size());
        std::fill(again.begin(), again.end(), 1);
        unpack_block(packed.data(), again.data(), again.size());
        bad += again != block;
    }
    check(!bad, "packed blocks of the tables");

    // More than may stay unpacked, half of it as rows and half as copies; read, changed, given back and taken again.
    std::vector<u64*> pieces;
    std::vector<u64> first(6000);
    constexpr size_t kPiece = 2048;
    auto renew = [&](size_t i) { first[i] = random(); for (size_t k = 0; k < kPiece; k++) pieces[i][k] = k % 16 ? first[i] + k : first[i]; };
    for (size_t i = 0; i < first.size(); i++) pieces.push_back((u64*)(i % 2 ? copy_memory(kPiece * 8) : table_memory(kPiece * 8))), renew(i);
    table_memory_written();
    pack_tables();
    Sleep(500);  // for the thread that packs
    bad = 0;
    for (int n = 0; n < 20000; n++) {
        size_t i = random() % first.size(), k = random() % kPiece;
        bad += pieces[i][k] != (k % 16 ? first[i] + k : first[i]);
        if (n % 97 == 0) renew(random() % first.size());
        if (n % 101 == 0 && i % 2) copy_free(pieces[i]), pieces[i] = (u64*)copy_memory(kPiece * 8), renew(i);
    }
    for (size_t i = 0; i < first.size(); i++)
        for (size_t k = 0; k < kPiece; k++) bad += pieces[i][k] != (k % 16 ? first[i] + k : first[i]);
    check(!bad, "memory of the tables");

    // A table of the server, read twice, in memory that is packed meanwhile.
    std::string rows_text, path = kGuestFiles + "/test/mst_decoded/T.ndjson";
    std::vector<std::string> table_rows;
    for (int i = 0; i < 3000; i++) {
        std::string r = "{";
        for (int k = 0; k < 30; k++) r += (k ? ",\"c" : "\"c") + std::to_string(k) + "\":\"" + (pick(3) ? "0" : std::to_string(random())) + (pick(30) ? "" : " and more text than fits into it") + "\"";
        table_rows.push_back(r + "}");
        rows_text += table_rows.back() + (pick(9) ? "\n" : " \r\n\n");
    }
    make_parents(host_path(path));
    write_file(host_path(path), rows_text);
    wrong.clear();
    std::vector<Value> kept[2] = {std::vector<Value>(3000), std::vector<Value>(3000)};
    for (auto& all : kept) {
        table_opened(path.c_str());
        for (size_t i = 0; i < all.size(); i++) read_table_row(table_rows[i], &all[i]);
    }
    pack_tables();
    Sleep(1000);
    Text name("c7");
    for (int round = 0; round < 3; round++)
        for (size_t i = 0; i < 3000; i++) {
            Value plain;
            guest_call(read_value, Text(table_rows[i]).bytes, &plain);
            if (round && i % 100 == 50) *(i32*)guest_call(find, &plain, name.bytes) = 9, *(i32*)guest_call(fast_find, &kept[0][i], name.bytes) = 9;  // the game changes one
            for (auto& all : kept)
                if (server_json_text(&plain) != server_json_text(&all[i]) || guest_call(fast_look, &all[i], name.bytes) != guest_call(look, &all[i], name.bytes)) wrong += " " + std::to_string(i);
            guest_call(fast_free, &plain);
        }
    check(wrong.empty() && is_lazy((void*)kept[1][5].lists[3]), ("rows of a table " + wrong.substr(0, 300)).c_str());
    remove_tree(host_path(kGuestFiles + "/test"));

    // Japanese insignias, only in the tables that ask for them or give them.
    check(with_our_insignias(R"({"SJ56uhz2":"300001832","HS7V6Ww1":"20:271001300:20,20:260000100:10,20:260000270:5"})") ==
              R"({"SJ56uhz2":"300001832","HS7V6Ww1":"20:271001300:20,20:1209001294:10,20:1209001274:5"})" &&
          with_our_insignias(R"({"qo3PECw6":"42510101","dX6cor8j":"20:260000100:50"})") == R"({"qo3PECw6":"42510101","dX6cor8j":"20:1209001294:50"})" &&
          with_our_insignias(R"({"rYGk3Q7t":"4011807","dX6cor8j":"20:260000100:20:100"})") == R"({"rYGk3Q7t":"4011807","dX6cor8j":"20:1209001294:20:100"})" &&
          with_our_insignias(R"({"SJ56uhz2":"1","HS7V6Ww1":"20:260000010:10"})") == R"({"SJ56uhz2":"1","HS7V6Ww1":"20:260000010:10"})" &&
          with_our_insignias(R"({"tL6G9egd":"20:260000100:"})") == R"({"tL6G9egd":"20:260000100:"})", "insignias of recipes and rewards");
    Value recipe;
    check(read_table_row(R"({"SJ56uhz2":"300001832","HS7V6Ww1":"20:260000100:10"})", &recipe) &&
          server_json_text(&recipe).find("20:1209001294:10") != std::string::npos, "insignias in a row of the server");
    auto loot = open_asset("rules/content/battle/F_MONSTER_PARTS_MST.tsv");
    check(loot && loot->bytes.find("20:260000100:") == loot->bytes.npos && loot->bytes.find("20:260000270:") == loot->bytes.npos &&
              loot->bytes.find("20:1209001294:16:100") != loot->bytes.npos && loot->bytes.find("20:1209001274:16:100") != loot->bytes.npos, "insignias in the loot of battles");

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

    auto [frost, fast_frost] = of("paint_frost");
    std::vector<u8> fog(0xd9a80);
    guest_call(frost + 0xba0, fog.data());  // makes the tables
    bad = std::ranges::count(fog, 0) == (ptrdiff_t)fog.size();
    double spent[2] = {};
    for (int n = 0; n < 40; n++) {
        float when = n < 4 ? (float)n * 1.25f - 1 : (float)pick(1000000) / 7919;
        std::vector<u8> pictures[2];
        for (int fast = 0; fast < 2; fast++) {
            double start = seconds();
            auto* p = (const u8*)guest_call(fast ? fast_frost : frost, fog.data(), when);
            spent[fast] += seconds() - start;
            pictures[fast].assign(p, p + 344 * 212 * 4);
        }
        bad += pictures[0] != pictures[1];
    }
    logf("the fog: %.1f ms, natively %.2f ms", spent[0] * 25, spent[1] * 25);
    check(!bad, ("pictures of the fog, different: " + std::to_string(bad)).c_str());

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

    // Rows of the lists of events, groups of events, and units. All numbers are made up.
    struct Row { u64 functions; i32 owners, a[7]; i32 number, dungeon, mission, b[(0xec - 0x34) / 4], series, c[(0x1dc - 0xf0) / 4], shift, d, order, e[8]; };
    static_assert(offsetof(Row, number) == 0x28 && offsetof(Row, series) == 0xec && offsetof(Row, shift) == 0x1dc && offsetof(Row, order) == 0x1e4);
    std::vector<Row> rows(200);
    std::vector<u64*> begins;  // where the game finds the functions that begin to read a list
    for (std::string name : {"24SpDungeonCondMstResponse", "27SeasonEventGroupMstResponse", "34SeasonEventGroupAbilityMstResponse", "30SeasonEventScheduleMstResponse", "15UnitMstResponse"}) {
        u64 *table = (u64*)game_symbol(("_ZTV" + name).c_str()), begin = game_symbol(("_ZN" + name + "13onReadStartedEv").c_str());
        begins.push_back(std::find(table, table + 10, begin));
        if (begins.back() == table + 10) die("%s has no onReadStarted", name.c_str());
    }
    watch_lists();
    auto fill = [&](u64 begin) {
        for (auto& r : rows) {
            r = {game_symbol("_ZTVN7cocos2d3RefE") + 16, 100000, {}, (i32)pick(40), (i32)pick(40), (i32)pick(300), {}, (i32)pick(40), {}, (i32)pick(40), 0, (i32)pick(4), {}};
        }
        i32 response[12] = {};
        response[9] = 1;  // goes on with the list, so the original does nothing
        guest_call(begin, response);
    };
    std::vector<Row*> at;
    for (auto& r : rows) at.push_back(&r);
    struct { i64 count, room; Row** at; } items = {200, 200, at.data()};
    struct { u8 a[16]; u32 count; } hashes = {{}, 200};
    struct Element { u8 key[0x108]; Row* row; void *table, *before; Element* next; };
    std::vector<Element> elements(200);
    for (size_t i = 0; i < 200; i++) elements[i] = {{}, at[i], &hashes, nullptr, i < 199 ? &elements[i + 1] : nullptr};
    void *list[7] = {}, *units[7] = {};
    list[6] = &items, units[6] = elements.data();
    auto in_array = [](u64 array) {  // cocos2d::__Array
        auto* a = *(decltype(items)**)(array + 0x30);
        return std::vector<Row*>(a->at, a->at + (i32)a->count);
    };
    bad = 0;
    int found = 0;
    for (u64* begin : begins) {
        // Other rows at the same addresses, as when the game reads a list again. Only that call tells the index.
        fill(*begin);
        for (items.count = 200; items.count >= 0; items.count -= 100)
            for (int id = -1; id < 310; id++) {
                for (const char* name : {"16getMstWithAreaIdEi", "19getMstWithMissionIdEi"}) bad += guest_call(of(name).first, list, id) != guest_call(of(name).second, list, id);
                for (const char* name : {"23getMstListWithDungeonIdEi", "24getListWithSeasonEventIdEi", "17getSeriesUnitListEi"}) {
                    void* from = name[2] == 'g' && name[5] == 'S' ? units : list;
                    auto a = in_array(guest_call(of(name).first, from, id)), b = in_array(guest_call(of(name).second, from, id));
                    bad += a != b, found += (int)a.size();
                }
                for (int order = 0; order < 4; order++) bad += guest_call(of("getNeoVisionShiftUnit").first, units, id, order) != guest_call(of("getNeoVisionShiftUnit").second, units, id, order);
            }
        items.count = 200;
    }
    check(!bad && found > 1000, ("lists of events and units, found " + std::to_string(found)).c_str());
}

// Pictures are kept as runs of points; here with every kind of end.
static void compare_packed_points() {
    std::mt19937 random(2);
    int bad = 0;
    for (size_t n = 0; n < 3000; n++) {
        std::vector<u32> points(n), again(n);
        u32 colours = 1 + (u32)(n % 4);  // one: a single run
        for (size_t i = 0; i < n; i++) points[i] = n % 7 == 0 ? (u32)i : i % 16 < n % 16 ? 5 : random() % colours;
        unpack_points(pack_points(points.data(), n), again.data());
        bad += points != again;
    }
    check(!bad, ("packed points, different: " + std::to_string(bad)).c_str());
}

// A closed file of the game's data waits to be opened again. It must not show old contents.
static void reopen_data_files() {
    std::string file = kGuestFiles + "/mst/selftest.dat", other = kGuestFiles + "/selftest.new";
    auto import = [](const char* name, auto... a) { return guest_call(find_import(name), a...); };
    auto write = [&](const std::string& to, const char* text) {
        u64 f = import("fopen", to.c_str(), "wb");
        import("fputs", text, f), import("fclose", f);
    };
    auto read = [&] {
        char text[8] = {};
        u64 f = import("fopen", file.c_str(), "rb");
        if (!f) return std::string("none");
        import("fread", text, 1, 3, f), import("fclose", f);
        return std::string(text);
    };
    make_parents(host_path(file));
    write(file, "one");
    std::string got = read() + read();
    write(file, "two");
    got += read();
    write(other, "six");
    import("rename", other.c_str(), file.c_str());
    got += read();
    write_file_atomic(host_path(file), "ten");
    got += read();
    import("remove", file.c_str());
    got += read();
    check(got == "oneonetwosixtennone", ("files opened again: " + got).c_str());
}

static void check_presentation() {
    SDL_Window* window = SDL_GL_GetCurrentWindow();
    SDL_GLContext context = SDL_GL_GetCurrentContext();
    gl_start_frames(window);
    auto bound = [=] { return SDL_GL_GetCurrentWindow() == window && SDL_GL_GetCurrentContext() == context; };
    auto detach = [=] { return SDL_GL_MakeCurrent(window, nullptr) == 0; };
    check(gl_ask(detach), "detach before restore");
    gl_restore_window();
    check(gl_ask(bound), "window restored with its original OpenGL context");
    double before = gl_shown();
    check(gl_ask(detach), "detach before swap");
    gl_end_frame(true);
    check(gl_ask(bound) && gl_shown() == before, "failed swap reconnects without counting a frame");
    gl_end_frame(true);
    gl_finish();
    check(gl_shown() > before, "the following frame reaches the window");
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
    compare_packed_points();
    reopen_data_files();
    check_presentation();
    return !failures;
}
