// The JSON of the server that was added to the game: it reads and writes its save, its tables and its replies with it, and
// copies whole trees. Native versions of its functions, and small memory for the rows of its tables.
#include <mimalloc.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include "faster.h"
#include "guest.h"
#include "guest_string.h"
#include "host.h"
#include "insignia.h"
#include "lazy.h"
#include "libc.h"
#include "tables.h"

// The reader for strings in the server that was added to the game: `at` is before the opening quote.
struct Reader {
    String* text;
    u64 at;
};
static bool read_hex(Reader& r, std::string_view s, u32& x) {
    if (r.at + 4 > s.size()) return false;
    x = 0;
    for (int i = 0; i < 4; i++) {
        u8 c = (u8)s[r.at++];
        if ((u8)(c - '0') < 10) c -= '0';
        else if ((u8)(c - 'a') < 6) c -= 'a' - 10;
        else if ((u8)(c - 'A') < 6) c -= 'A' - 10;
        else return false;
        x = x << 4 | c;
    }
    return true;
}
static bool read_string(Reader& r, std::string_view s, std::string& out) {
    if (r.at >= s.size() || s[r.at] != '"') return false;
    r.at++;
    for (;;) {
        size_t to = std::min(s.find_first_of("\"\\", r.at), s.size());
        out.append(s, r.at, to - r.at);
        r.at = to + 1;
        if (to == s.size()) return r.at--, false;
        if (s[to] == '"') return true;
        if (r.at >= s.size()) return false;
        char c = s[r.at++];
        if (c == 'u') {
            u32 x, low;
            if (!read_hex(r, s, x)) return false;
            if (x >> 10 == 0x36 && r.at + 6 <= s.size() && s[r.at] == '\\' && s[r.at + 1] == 'u') {
                r.at += 2;
                if (!read_hex(r, s, low)) return false;
                x = low + (x << 10) + 0xfca02400;
            }
            char utf8[4];
            out.append(utf8, encode_utf8(x, utf8));
            continue;
        }
        static const char from[] = "\"\\/bfnrt", to_[] = "\"\\/\b\f\n\r\t";
        const char* which = c ? strchr(from, c) : nullptr;
        if (!which) return false;
        out += to_[which - from];
    }
}
static u32 read_server_string(Reader* r, String* out) {
    std::string s;
    bool ok = read_string(*r, r->text->view(), s);
    out->append(s);
    return ok;
}

// ---- the JSON values of that server. It copies whole trees and reads and writes its save and replies with them.

struct ServerMember;
struct ServerValue {
    i32 type;
    bool boolean;
    double number;
    String text;
    ServerValue *items, *items_end, *items_limit;
    ServerMember *members, *members_end, *members_limit;
};
struct ServerMember {
    String name;
    ServerValue value;
};
static_assert(sizeof(ServerValue) == 0x58 && sizeof(ServerMember) == 0x70);

static bool is_table(const void* p) { return (u64)p - kTablesAt < kTablesSize; }
// Most copies are gone after one answer. But for some events the server makes 200,000 rows with parts of several tables, and
// keeps them.
static void* memory_for_copy(size_t size) { return size >= 224 && use_table_memory() ? copy_memory(size) : guest_malloc(size); }

template <class T> struct ServerList { T *begin, *end, *limit; };
static void copy_members(ServerList<ServerMember>* to, const ServerMember* from, const ServerMember* end, u64 n);
static void copy_values(ServerList<ServerValue>* to, const ServerValue* from, const ServerValue* end, u64 n);
static void copy(ServerValue& to, const ServerValue& from) {
    to = from;
    if (from.text.is_large()) to.text.set(from.text.view());
    to.items = to.items_end = to.items_limit = nullptr;
    to.members = to.members_end = to.members_limit = nullptr;
    copy_values((ServerList<ServerValue>*)&to.items, from.items, from.items_end, from.items_end - from.items);
    copy_members((ServerList<ServerMember>*)&to.members, from.members, from.members_end, from.members_end - from.members);
}
// Both are called with an empty list.
static void copy_values(ServerList<ServerValue>* to, const ServerValue* from, const ServerValue* end, u64 n) {
    if (!n) return;
    to->begin = to->end = (ServerValue*)memory_for_copy(n * sizeof(ServerValue));
    to->limit = to->begin + n;
    for (; from != end; from++) copy(*to->end++, *from);
}
static void copy_members(ServerList<ServerMember>* to, const ServerMember* from, const ServerMember* end, u64 n) {
    if (!n) return;
    to->begin = to->end = (ServerMember*)memory_for_copy(n * sizeof(ServerMember));
    to->limit = to->begin + n;
    for (; from != end; from++, to->end++) {
        to->end->name = from->name;
        if (from->name.is_large()) to->end->name.set(from->name.view());
        copy(to->end->value, from->value);
    }
}

static void destroy_server_value(ServerValue* v) {
    if (is_table(v->members) || is_table(v->items)) return;  // those stay
    for (ServerMember* m = v->members; m != v->members_end; m++) {
        m->name.free();
        destroy_server_value(&m->value);
    }
    guest_free(v->members);
    for (ServerValue* x = v->items; x != v->items_end; x++) destroy_server_value(x);
    guest_free(v->items);
    v->text.free();
}

// Value& Value::operator[](const std::string&)
static ServerValue* member_of(ServerValue* v, const String* name) {
    if (!v->type) v->type = 5;  // an object
    std::string_view wanted = name->view();
    for (ServerMember* m = v->members; m != v->members_end; m++)
        if (m->name.view() == wanted) return &m->value;
    if (v->members_end == v->members_limit) {
        size_t n = v->members_end - v->members, room = std::max<size_t>(1, n * 2);
        if (is_lazy(v->members)) {
            auto* old = std::exchange(v->members, (ServerMember*)guest_malloc(room * sizeof(ServerMember)));
            memcpy(v->members, old, n * sizeof(ServerMember));
            guest_free(old);
        } else v->members = (ServerMember*)mi_realloc(v->members, room * sizeof(ServerMember));
        v->members_end = v->members + n;
        v->members_limit = v->members + room;
    }
    ServerMember* m = v->members_end++;
    memset(m, 0, sizeof *m);
    m->name.set(wanted);
    return &m->value;
}

// Appends a text in quotes, everything beyond ASCII as \uXXXX.
static void quote(std::string_view s, std::string& out) {
    static const char digits[] = "0123456789abcdef";
    auto code = [&](u32 x) {
        char b[6] = {'\\', 'u', digits[x >> 12 & 15], digits[x >> 8 & 15], digits[x >> 4 & 15], digits[x & 15]};
        out.append(b, 6);
    };
    out += '"';
    for (size_t i = 0; i < s.size(); i++) {
        u32 c = (u8)s[i];
        if (c >= 0x80) {
            int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
            if (more) c &= more == 3 ? 7 : more == 2 ? 15 : 31;
            for (; more && i + 1 < s.size(); more--) c = c << 6 | ((u8)s[++i] & 63);
            if (c >> 16) code(0xd800 + ((c - 0x10000) >> 10)), code(0xdc00 | (c & 0x3ff));
            else code(c);
            continue;
        }
        static const char special[] = "\b\t\n\f\r\"\\", names[] = "btnfr\"\\";
        const char* which = c ? strchr(special, (int)c) : nullptr;
        if (which) out += '\\', out += names[which - special];
        else if (c < 32) code(c);
        else out += (char)c;
    }
    out += '"';
}
static void write_server_string(const String* from, String* to) {
    std::string out;
    quote(from->view(), out);
    to->append(out);
}

// ---- values as text

static void number_text(double x, std::string& out) {
    if (!(x >= -9223372036854775808.0 && x < 9223372036854775808.0)) return;
    i64 whole = (i64)x;
    out += std::to_string(whole);
    double rest = std::abs(x - (double)whole);
    if (rest == 0) return;
    out += '.';
    for (int i = 0; i < 6; i++) {
        rest *= 10;
        int digit = (int)rest;
        out += (char)('0' + digit);
        rest -= digit;
    }
    while (out.back() == '0') out.pop_back();
}
static void simple_text(const ServerValue& v, std::string& out) {
    switch (v.type) {
        case 0: out += "null"; break;
        case 1: out += v.boolean ? "true" : "false"; break;
        case 2: v.text.view().empty() ? number_text(v.number, out) : (void)(out += v.text.view()); break;
        case 3: quote(v.text.view(), out); break;
    }
}

// One value in each line, with a space for each level.
static void write_lines(const ServerValue& v, int level, std::string& out) {
    if (v.type != 4 && v.type != 5) return simple_text(v, out);
    size_t n = v.type == 4 ? v.items_end - v.items : v.members_end - v.members;
    if (!n) { out += v.type == 4 ? "[]" : "{}"; return; }
    out += v.type == 4 ? '[' : '{';
    for (size_t i = 0; i < n; i++) {
        out += i ? ",\n" : "\n";
        out.append((size_t)level + 1, ' ');
        if (v.type == 5) quote(v.members[i].name.view(), out), out += ": ";
        write_lines(v.type == 4 ? v.items[i] : v.members[i].value, level + 1, out);
    }
    out += '\n';
    out.append((size_t)level, ' ');
    out += v.type == 4 ? ']' : '}';
}
static void write_server_lines(const ServerValue* v, i32 level, String* to) {
    std::string out;
    write_lines(*v, level, out);
    to->append(out);
}

static void write_line(const ServerValue& v, const char* comma, const char* colon, std::string& out) {
    if (v.type != 4 && v.type != 5) return simple_text(v, out);
    size_t n = v.type == 4 ? v.items_end - v.items : v.members_end - v.members;
    out += v.type == 4 ? '[' : '{';
    for (size_t i = 0; i < n; i++) {
        if (i) out += comma;
        if (v.type == 5) quote(v.members[i].name.view(), out), out += colon;
        write_line(v.type == 4 ? v.items[i] : v.members[i].value, comma, colon, out);
    }
    out += v.type == 4 ? ']' : '}';
}
static void write_server_line(const ServerValue* v, const char* comma, const char* colon, String* to) {
    std::string out;
    write_line(*v, comma, colon, out);
    to->append(out);
}

// ---- text to values

struct Parser {
    std::string_view s;
    size_t at = 0;
    bool stays;  // in the memory for that
    std::vector<ServerMember> members;  // of all open objects
    std::vector<ServerValue> items;     // of all open lists

    void* take(size_t size) { return stays ? table_memory(size) : guest_malloc(size); }
    void set(String& to, std::string_view text) {
        if (!stays || text.size() <= 22) return to.set(text);
        u64 capacity = (text.size() + 16) & ~15ull;
        char* room = (char*)take(capacity);
        memcpy(room, text.data(), text.size());
        room[text.size()] = 0;
        to.large = {capacity | 1, text.size(), room};
    }
    // The list is as long as it has to be: the game would double it again and again.
    template <class T> void close(std::vector<T>& all, size_t from, T*& begin, T*& end, T*& limit) {
        size_t n = all.size() - from;
        if (!n) return;
        begin = (T*)memcpy(take(n * sizeof(T)), &all[from], n * sizeof(T));
        end = limit = begin + n;
        all.resize(from);
    }

    void skip_space() { while (at < s.size() && (s[at] == ' ' || s[at] == '\n' || s[at] == '\r' || s[at] == '\t')) at++; }
    bool next(char c) {
        skip_space();
        return at < s.size() && s[at] == c && ++at;
    }
    bool literal(std::string_view word) { return s.substr(at, word.size()) == word && (at += word.size()); }

    bool text(String& to) {
        size_t end = s.find_first_of("\"\\", std::min(at + 1, s.size()));
        if (at < s.size() && s[at] == '"' && end != s.npos && s[end] == '"') {
            set(to, s.substr(at + 1, end - at - 1));
            at = end + 1;
            return true;
        }
        Reader r{nullptr, at};
        std::string all;
        bool ok = read_string(r, s, all);
        at = r.at;
        set(to, all);
        return ok;
    }

    bool number(double& to) {
        auto digit = [&] { return at < s.size() && (u8)(s[at] - '0') < 10; };
        size_t from = at;
        bool negative = at < s.size() && s[at] == '-', any = false;
        at += negative;
        double x = 0;
        for (; digit(); any = true) x = std::fma(x, 10, s[at++] - '0');
        if (at < s.size() && s[at] == '.') {
            at++;
            double part = 0.1;
            for (; digit(); any = true) x = std::fma(s[at++] - '0', part, x), part = part == 0.1 ? 0.01 : part / 10;
        }
        if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
            at++;
            bool down = at < s.size() && s[at] == '-';
            at += at < s.size() && (s[at] == '+' || s[at] == '-');
            u32 times = 0;
            while (digit()) times = times * 10 + (u32)(s[at++] - '0');
            while (times--) down ? x /= 10 : x *= 10;
        }
        to = negative ? -x : x;
        return at > from && any;
    }

    bool value(ServerValue& v, int depth) {
        if (depth > 64) return false;
        skip_space();
        if (at >= s.size()) return false;
        if (s[at] == '"') return v.type = 3, text(v.text);
        if (s[at] == '{') {
            at++, v.type = 5;
            size_t from = members.size();
            bool ok = next('}');
            while (!ok) {
                skip_space();
                ServerMember m{};
                bool good = text(m.name) && next(':') && value(m.value, depth + 1);
                members.push_back(m);
                if (good && next(',')) continue;
                if (!good || !(ok = next('}'))) break;
            }
            close(members, from, v.members, v.members_end, v.members_limit);
            return ok;
        }
        if (s[at] == '[') {
            at++, v.type = 4;
            size_t from = items.size();
            bool ok = next(']');
            while (!ok) {
                ServerValue x{};
                bool good = value(x, depth + 1);
                items.push_back(x);
                if (good && next(',')) continue;
                if (!good || !(ok = next(']'))) break;
            }
            close(items, from, v.items, v.items_end, v.items_limit);
            return ok;
        }
        if (literal("true")) return v.type = 1, v.boolean = true;
        if (literal("false")) return v.type = 1, true;
        if (literal("null")) return v.type = 0, true;
        v.type = 2;
        size_t from = at;
        if (!number(v.number)) return false;
        set(v.text, s.substr(from, at - from));
        return true;
    }
};

// Behind the calls of the two functions that read what stays, the rows of a table and a file with rules: the server keeps
// the values and changes none. Others read a table for one answer, and take it apart.
static u64 reads_a_table, reads_rules;
enum class Kind { row, rules, other };

static bool parse_json(std::string_view text, ServerValue& out, Kind kind) {
    static thread_local Parser p;
    p.stays = kind == Kind::rules ? use_table_memory() : kind == Kind::row && table_row(text, &out, sizeof out);
    if (p.stays && out.type) return true;  // this table was read before
    p.s = with_our_insignias(text), p.at = 0;
    bool ok = p.value(out, 0);
    p.skip_space();
    if (kind == Kind::row && p.stays) table_row_done(&out, sizeof out);
    if (p.stays) table_memory_written();
    return ok && p.at == p.s.size();
}
// bool parse(const std::string& text, Value& out): the value is still empty
static void parse_server_json(Cpu& c) {
    Kind kind = c.r[30] == reads_a_table ? Kind::row : c.r[30] == reads_rules ? Kind::rules : Kind::other;
    c.r[0] = parse_json(((String*)c.r[0])->view(), *(ServerValue*)c.r[1], kind);
}
bool read_table_row(std::string_view text, void* value) { return parse_json(text, *(ServerValue*)value, Kind::row); }

// PartyDeckEditRequest supplies the members and their starting forms in separate
// fields. Keep the choice on the deck member: the same instance can be in several
// normal or event decks, each with a different starting form.
// In 0.2.14 the game keeps it itself, but for all decks of one kind of event together: the last deck with that unit wins there.
struct PartyCode {  // the lines that look these fields up
    u64 editing = 0, reading[3] = {};  // where the lookup returns to
    int new_members;                   // the array that is about to be saved, from the stack pointer
    int members, index;                // registers with the members that are read, and which of them; members -1: at 0x48 from the stack pointer
};
static PartyCode party_code;
static const ServerValue* field(const ServerValue& v, std::string_view key) {
    for (auto* m = v.members; m != v.members_end; ++m)
        if (m->name.view() == key) return &m->value;
    return nullptr;
}

static void save_forms(const ServerValue& row, ServerValue& members) {
    auto* forms = field(row, "w1JG7i9j");
    if (!forms || forms->type != 3 || members.type != 4) return;
    String key;
    key.set("brave_shift");
    std::string_view csv = forms->text.view();
    while (!csv.empty()) {
        auto pair = csv.substr(0, csv.find(','));
        csv.remove_prefix(std::min(pair.size() + 1, csv.size()));
        size_t colon = pair.find(':');
        if (!colon || colon == pair.npos) continue;
        auto order = pair.substr(colon + 1);
        if (order != "0" && order != "1") continue;
        for (auto* member = members.items; member != members.items_end; ++member) {
            auto* id = field(*member, "instance_id");
            if (!id || id->text.view() != pair.substr(0, colon)) continue;
            auto* shift = member_of(member, &key);
            shift->type = 2;
            shift->number = order == "1";
            shift->text.replace(order);
            break;
        }
    }
}

// ---- looking into an object

// const Value* find(const Value&, const std::string& name), or null. All rows of a table have the same columns, so the
// place where this name was the last time is tried first.
static const ServerValue* find_member(const ServerValue* v, const String* name) {
    if (v->type != 5) return nullptr;
    std::string_view wanted = name->view();
    if (wanted == "G4L0YIB2" && party_code.editing && cpu().r[30] == party_code.editing) {
        // The name is looked up just before committing the parsed member array.
        save_forms(*v, *(ServerValue*)(cpu().sp() + (u64)party_code.new_members));
    }
    if (wanted == "brave_shift" && std::find(std::begin(party_code.reading), std::end(party_code.reading), cpu().r[30]) != std::end(party_code.reading)) {
        // The reply walks the deck members but asks what they wear, or the roster, for this field.
        auto& c = cpu();
        auto* members = party_code.members < 0 ? *(ServerValue**)(c.sp() + 0x48) : (ServerValue*)c.r[party_code.members];
        auto i = c.r[party_code.index];
        if (members && members->type == 4 && i < (size_t)(members->items_end - members->items))
            if (auto* shift = field(members->items[i], wanted)) return shift;
    }
    size_t n = v->members_end - v->members;
    static thread_local u32 places[256];
    u32* place = nullptr;
    if (is_lazy(v->members)) {
        u32 h = (u32)wanted.size();
        for (char c : wanted.substr(0, 8)) h = h * 31 + (u8)c;
        place = &places[(h ^ h >> 8) & 255];
        if (*place < n && v->members[*place].name.view() == wanted) return &v->members[*place].value;
    }
    for (size_t i = 0; i < n; i++) {
        if (v->members[i].name.view() != wanted) continue;
        if (place) *place = (u32)i;
        return &v->members[i].value;
    }
    return nullptr;
}

// As Python writes it, because that server was written in Python first.
static void python_text(const ServerValue& v, String* out) {
    std::string s;
    switch (v.type) {
        case 0: return out->set("None");
        case 1: return out->set(v.boolean ? "True" : "False");
        case 3: return out->set(v.text.view());
        case 2: simple_text(v, s); break;
        default: write_lines(v, 0, s);
    }
    out->set(s);
}
static void text_of_value(Cpu& c) { python_text(*(ServerValue*)c.r[0], (String*)c.r[8]); }
// std::string text(const Value&, const std::string& name, const std::string& otherwise)
static void text_of_member(Cpu& c) {
    const ServerValue* v = find_member((ServerValue*)c.r[0], (String*)c.r[1]);
    if (v && v->type) python_text(*v, (String*)c.r[8]);
    else ((String*)c.r[8])->set(((String*)c.r[2])->view());
}

// Splits the lists of the tables, like 22:1500000152:2, 20:1209001390:100 for what a recipe costs. The server reads the
// numbers without room for a space, and some rows have one, so that recipe failed. So this one also cuts the space around a number.
static std::string_view without_space(std::string_view s) {
    static constexpr char kSpace[] = " \t\n\r";
    size_t from = s.find_first_not_of(kSpace);
    return from == s.npos ? s.substr(0, 0) : s.substr(from, s.find_last_not_of(kSpace) + 1 - from);
}
enum { kKeepLast, kDropLast, kTrim };  // an empty part at the end counts, does not count, all parts are trimmed and empty ones do not count
static void split_text(Cpu& c) {
    std::string_view s = ((String*)c.r[0])->view();
    char separator = (char)c.r[1];
    int how = (int)c.r[2];
    std::vector<std::string_view> parts;
    for (size_t at = 0; at < s.size() || (at == s.size() && how == kKeepLast);) {
        size_t end = std::min(s.find(separator, at), s.size());
        std::string_view part = s.substr(at, end - at), inner = without_space(part);
        bool number = !inner.empty() && std::all_of(inner.begin(), inner.end(), [](char x) { return (u8)(x - '0') < 10; });
        if (how != kTrim || !inner.empty()) parts.push_back(how == kTrim || number ? inner : part);
        if (end == s.size()) break;
        at = end + 1;
    }
    auto& to = *(ServerList<String>*)c.r[8];
    to.begin = to.end = parts.empty() ? nullptr : (String*)guest_malloc(parts.size() * sizeof(String));
    for (auto part : parts) (to.end++)->set(part);
    to.limit = to.end;
}

// ---- for the test

std::string server_json_text(const void* value) {
    auto& v = *(const ServerValue*)value;
    char number[32];
    snprintf(number, sizeof number, "%a", v.number);
    std::string r = std::to_string(v.type) + (v.boolean ? "t" : "f") + number + "'" + std::string(v.text.view()) + "'[";
    for (const ServerValue* x = v.items; x != v.items_end; x++) r += server_json_text(x) + ",";
    r += "]{";
    for (const ServerMember* m = v.members; m != v.members_end; m++) r += std::string(m->name.view()) + ":" + server_json_text(&m->value) + ",";
    return r + "}";
}

std::vector<Faster> with_server_functions(std::vector<Faster> all) {
    u64 edit = moved_function(0x40bf644, 0x910343e1d28688e8, 0x44, 0x71e7e3e99b8580ca);
    u64 reply = moved_function(0x3f94680, 0x528d2d09528002c8, 0xfc, 0xb45ed3e0f0c9d8d);
    if (edit && reply) party_code = {edit + 0x28, {reply + 0x30, reply + 0x98, reply + 0xfc}, 0x180, 28, 27};
    else {  // 0.2.13
        edit = moved_function(0x40aae20, 0xf85b83a9385b03a8, 0x150, 0x30b57ae186ee3b3c);
        reply = moved_function(0x3f85c20, 0x390323e8910323e1, 0x490, 0x42e92fc718d41a2e);
        if (edit && reply) party_code = {edit + 0x134, {reply + 0x470}, 0xc0, -1, 22};
        else logf("the starting forms of units are not kept for each party");
    }
    // the ends of both functions, up to the call: the rest holds places of data that move with each version
    if (u64 part = moved_function(0x402ba7c, 0x910463e391006000, 0x274, 0xc42fe89b759d52a5)) reads_a_table = part + 0x274;
    if (u64 part = moved_function(0x402d2a8, 0xaa1303e1910083e8, 0x120, 0x48d382629b1f11b4)) reads_rules = part + 0x120;
    all.insert(all.end(), {
        {"@404ae48 read_string", bind("read_string", read_server_string), 0x2221a070154acf45, 776, 0xa9402808d10103ff},
        {"@404c80c write_string", bind("write_string", write_server_string), 0xdd6eb6e92978a205, 892, 0xa9054ff4a9ba7bfd},
        {"@404c5f4 member_of", bind("member_of", member_of), 0x978a65c5e8271d5f, 536, 0xb9400008d102c3ff},
        {"@3f14bf0 copy_values", bind("copy_values", copy_values), 0x2207213e7bfec511, 352, 0xf9000bfba9ba7bfd},
        {"@3f14d50 copy_members", bind("copy_members", copy_members), 0xcc3680b0f686f162, 584, 0xf9000bfba9ba7bfd},
        {"@3f14020 destroy_value", bind("destroy_value", destroy_server_value), 0x9d1eb1a83c761978, 168, 0xa9024ff4a9bd7bfd},
        {"@4092428 split_text", bind_raw("split_text", split_text), 0x3f1eb0aaa1b9b6cf, 816, 0xa9057bfdd102c3ff},
        {"@404bddc write_lines", bind("write_lines", write_server_lines), 0xe0a5146bb81c71c9, 1028, 0xb9400008d101c3ff},
        {"@404c214 write_compact", bind("write_compact", write_server_line), 0x75064ad1168e00ba, 512, 0xb9400008a9bb7bfd},
        {"@4049f50 parse_server", bind_raw("parse_server", parse_server_json), 0x910e4d8a41c1a38d, 236, 0xf90013f3d100c3ff},
        {"@3fef1e0 find_member", bind("find_member", find_member), 0x786d04cbd6acb34f, 188, 0xb9400008a9bc7bfd},
        {"@3fef0b4 text_of_value", bind_raw("text_of_value", text_of_value), 0x56ee65150743e5b6, 264, 0x7100053fb9400009},
        {"@3fef29c text_of_member", bind_raw("text_of_member", text_of_member), 0xe3043781a30e7838, 288, 0xb9400009a9bb7bfd},
    });
    return all;
}
