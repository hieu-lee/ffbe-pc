#include "faster.h"

#include <mimalloc.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <json.hpp>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "android.h"
#include "exchange.h"
#include "guest.h"
#include "guest_string.h"
#include "host.h"
#include "insignia.h"
#include "libc.h"

// ---- text to numbers: the game puts the text into a stringstream and reads the number from there

static bool space(char c) { return c == ' ' || (u8)(c - 9) < 5; }

// `stream >> number` of an integer that is 0 before.
template <class T> static T number(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && space(s[i])) i++;
    s = s.substr(i);
    bool negative = !s.empty() && s[0] == '-', digits = false;
    unsigned __int128 x = 0;
    for (i = !s.empty() && (s[0] == '-' || s[0] == '+'); i < s.size() && (u8)(s[i] - '0') < 10; i++) {
        if (x <= UINT64_MAX) x = x * 10 + (u8)(s[i] - '0');
        digits = true;
    }
    if (!digits) return 0;
    if constexpr (std::is_signed_v<T>) {
        unsigned __int128 limit = (unsigned __int128)std::numeric_limits<T>::max() + negative;
        x = std::min(x, limit);
        return (T)(negative ? -(__int128)x : (__int128)x);
    } else {
        if (x > std::numeric_limits<T>::max()) return std::numeric_limits<T>::max();
        return (T)(negative ? -(u64)x : (u64)x);
    }
}

template <class T> static u64 number_of(const String* s) {
    return (std::make_unsigned_t<T>)number<T>(s->view());
}
static u64 int_of_text(const char* s) { return s ? (u32)number<i32>(s) : 0; }

// The first number of a list like 12:30.
static bool first_number(std::string_view s, i32& x) {
    s = s.substr(0, s.find('\0'));
    size_t from = s.find_first_not_of(':');
    if (from == s.npos || s == " ") return false;
    s = s.substr(from);
    x = number<i32>(s.substr(0, s.find(':')));
    return true;
}

// BattleUtils::compDmgFrame(a, b): a comes first
static u32 frame_before(const String* a, const String* b) {
    if (a->view().empty()) return 1;
    if (b->view().empty()) return 0;
    i32 x, y;
    if (!first_number(a->view(), x)) return 1;
    if (!first_number(b->view(), y)) return 0;
    return x < y;
}

// ---- JSON: picojson of the game

enum class Type : i32 { null, boolean, number, string, array, object };
struct Tree;
struct Array;
struct Value {
    Type type;
    union { bool boolean; double number; String* string; Array* array; Tree* object; };
};
struct Array { Value *begin, *end, *limit; };
struct Node {
    Node *left, *right, *parent;
    bool black;
    String key;
    Value value;
};
struct Tree {
    Node* first;
    Node* root;  // the address of this field is the end: a node whose left child is the root
    u64 size;
    Node* end() { return (Node*)&root; }
};
static_assert(sizeof(Value) == 16 && offsetof(Node, key) == 32 && offsetof(Node, value) == 56);

static void destroy(Value& v);
static void destroy(Node* n) {
    for (Node* next; n; n = next) {
        destroy(n->left);
        next = n->right;
        destroy(n->value);
        n->key.free();
        guest_free(n);
    }
}
static void destroy(Value& v) {
    if (v.type == Type::string) {
        v.string->free();
        guest_free(v.string);
    } else if (v.type == Type::array) {
        for (Value* x = v.array->begin; x != v.array->end; x++) destroy(*x);
        guest_free(v.array->begin);
        guest_free(v.array);
    } else if (v.type == Type::object) {
        destroy(v.object->root);
        guest_free(v.object);
    }
}
static void destroy_value(Value* v) { destroy(*v); }

static void rotate(Node* x, bool left) {
    Node* y = left ? x->right : x->left;
    Node*& inner = left ? y->left : y->right;
    (left ? x->right : x->left) = inner;
    if (inner) inner->parent = x;
    y->parent = x->parent;
    (x == x->parent->left ? x->parent->left : x->parent->right) = y;
    inner = x;
    x->parent = y;
}

static void insert(Tree& t, Node* parent, Node*& place, Node* x) {
    x->left = x->right = nullptr;
    x->parent = parent;
    place = x;
    if (t.first->left) t.first = t.first->left;
    t.size++;
    x->black = x == t.root;
    while (x != t.root && !x->parent->black) {
        Node *p = x->parent, *g = p->parent;
        bool left = p == g->left;
        if (Node* uncle = left ? g->right : g->left; uncle && !uncle->black) {
            p->black = uncle->black = true;
            g->black = g == t.root;
            x = g;
            continue;
        }
        if (x == (left ? p->right : p->left)) rotate(p, left), p = x;
        p->black = true;
        g->black = false;
        rotate(g, !left);
        break;
    }
}

static Value& member(Tree& t, std::string_view key) {
    Node *parent = t.end(), **place = &t.root;
    while (*place) {
        parent = *place;
        int order = key.compare(parent->key.view());
        if (!order) return parent->value;
        place = order < 0 ? &parent->left : &parent->right;
    }
    Node* x = (Node*)guest_malloc(sizeof(Node));
    x->key.set(key);
    x->value.type = Type::null;
    insert(t, parent, *place, x);
    return x->value;
}

struct Input {
    const char *at, *end;
    int last = 0;  // -1 at the end
    bool again = false;
    int line = 1;

    int get() {
        if (again) {
            again = false;
            return last;
        }
        if (at == end) return last = -1;
        if (last == '\n') line++;
        return last = (u8)*at++;
    }
    void back() { again = last != -1; }
    void skip_space() {
        int c;
        do c = get();
        while (c == ' ' || c == '\t' || c == '\n' || c == '\r');
        back();
    }
    bool expect(int c) {
        skip_space();
        if (get() == c) return true;
        back();
        return false;
    }
    bool match(const char* s) {
        for (; *s; s++)
            if (get() != *s) {
                back();
                return false;
            }
        return true;
    }
    int hex4() {
        int x = 0;
        for (int i = 0; i < 4; i++) {
            int c = get();
            if (c == -1) return -1;
            if (c >= '0' && c <= '9') c -= '0';
            else if (c >= 'A' && c <= 'F') c -= 'A' - 10;
            else if (c >= 'a' && c <= 'f') c -= 'a' - 10;
            else {
                back();
                return -1;
            }
            x = x * 16 + c;
        }
        return x;
    }
};

static bool parse_code(std::string& s, Input& in) {
    int c = in.hex4();
    if (c == -1) return false;
    if (0xd800 <= c && c <= 0xdfff) {
        if (0xdc00 <= c) return false;  // the second half of a pair
        if (in.get() != '\\' || in.get() != 'u') {
            in.back();
            return false;
        }
        int second = in.hex4();
        if (!(0xdc00 <= second && second <= 0xdfff)) return false;
        c = ((c - 0xd800) << 10 | (second - 0xdc00)) + 0x10000;
    }
    if (c < 0x80) s += (char)c;
    else {
        if (c < 0x800) s += (char)(0xc0 | c >> 6);
        else {
            if (c < 0x10000) s += (char)(0xe0 | c >> 12);
            else {
                s += (char)(0xf0 | c >> 18);
                s += (char)(0x80 | (c >> 12 & 0x3f));
            }
            s += (char)(0x80 | (c >> 6 & 0x3f));
        }
        s += (char)(0x80 | (c & 0x3f));
    }
    return true;
}

// Reads up to the closing quote. `text` is a part of the input, or `room` when something was escaped.
static bool parse_text(std::string_view& text, std::string& room, Input& in) {
    if (!in.again) {
        const char* p = in.at;
        while (p != in.end && *p != '"' && *p != '\\' && (u8)*p >= ' ') p++;
        if (p != in.end && *p == '"') {
            text = {in.at, (size_t)(p - in.at)};
            if (in.last == '\n') in.line++;
            in.last = '"';
            in.at = p + 1;
            return true;
        }
    }
    room.clear();
    bool ok = false;
    for (;;) {
        int c = in.get();
        if (c < ' ') {
            in.back();
            break;
        }
        if (c == '"') {
            ok = true;
            break;
        }
        if (c == '\\') {
            c = in.get();
            if (c == 'u') {
                if (!parse_code(room, in)) break;
                continue;
            }
            static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
            const char* which = c > 0 ? strchr(from, c) : nullptr;
            if (!which) break;
            c = to[which - from];
        }
        room += (char)c;
    }
    text = room;
    return ok;
}

static bool parse_number(Value& v, Input& in) {
    const char* from = in.at - 1;  // the first character has been read and put back
    char c;
    in.again = false;
    const char* p = from;
    while (p != in.end && (c = *p, (u8)(c - '0') < 10 || c == '+' || c == '-' || c == 'e' || c == 'E' || c == '.')) p++;
    in.at = p;
    in.last = (u8)p[-1];
    in.get();
    in.back();
    double x = 0;
    const char* digits = from + (*from == '-');
    bool ok = true;
    if (p - digits <= 15 && p != digits && std::all_of(digits, p, [](char c) { return (u8)(c - '0') < 10; })) {
        for (; digits != p; digits++) x = x * 10 + (*digits - '0');
        if (*from == '-') x = -x;
    } else {
        std::string s(from, p);
        char* end;
        x = text_to_double(s.c_str(), &end);
        ok = end == s.c_str() + s.size();
    }
    destroy(v);
    v.type = Type::number;
    v.number = x;
    return ok;
}

static bool parse(Value& v, Input& in);

static bool parse_array(Value& v, Input& in) {
    destroy(v);
    v.array = (Array*)mi_zalloc(sizeof(Array));
    v.type = Type::array;
    if (in.expect(']')) return true;
    do {
        Array& a = *v.array;
        if (a.end == a.limit) {
            size_t n = a.end - a.begin, room = std::max<size_t>(1, n * 2);
            a.begin = (Value*)mi_realloc(a.begin, room * sizeof(Value));
            a.end = a.begin + n;
            a.limit = a.begin + room;
        }
        a.end->type = Type::null;
        if (!parse(*a.end++, in)) return false;
    } while (in.expect(','));
    return in.expect(']');
}

static bool parse_object(Value& v, Input& in) {
    destroy(v);
    Tree* t = v.object = (Tree*)mi_zalloc(sizeof(Tree));
    t->first = t->end();
    v.type = Type::object;
    if (in.expect('}')) return true;
    std::string room;
    do {
        std::string_view key;
        if (!in.expect('"') || !parse_text(key, room, in) || !in.expect(':')) return false;
        Value x{};
        if (!parse(x, in)) {
            destroy(x);
            return false;
        }
        Value& place = member(*t, key);
        destroy(place);
        place = x;
    } while (in.expect(','));
    return in.expect('}');
}

static bool parse(Value& v, Input& in) {
    in.skip_space();
    int c = in.get();
    auto simple = [&](const char* rest, Type type, bool b) {
        if (!in.match(rest)) return false;
        destroy(v);
        v.type = type;
        if (type == Type::boolean) v.boolean = b;
        return true;
    };
    switch (c) {
        case 'n': return simple("ull", Type::null, false);
        case 'f': return simple("alse", Type::boolean, false);
        case 't': return simple("rue", Type::boolean, true);
        case '[': return parse_array(v, in);
        case '{': return parse_object(v, in);
        case '"': {
            std::string_view text;
            std::string room;
            bool ok = parse_text(text, room, in);
            destroy(v);
            v.type = Type::string;
            v.string = (String*)guest_malloc(sizeof(String));
            v.string->set(text);
            return ok;
        }
    }
    in.back();
    return ((u8)(c - '0') < 10 && c > 0) || c == '-' ? parse_number(v, in) : false;
}

// Iterator picojson::parse(value& out, const Iterator& first, const Iterator& last, std::string* error)
static const char* parse_json(Value* out, const char* const* first, const char* const* last, String* error) {
    Input in{*first, *last};
    if (!parse(*out, in) && error) {
        std::string text = "syntax error at line " + std::to_string(in.line) + " near: ";
        for (int c; (c = in.get()) != -1 && c != '\n';)
            if (c >= ' ') text += (char)c;
        error->replace(text);
    }
    return in.at;
}

// std::string picojson::value::to_str() const
static void value_text(Cpu& c) {
    auto& v = *(Value*)c.r[0];
    auto* out = (String*)c.r[8];
    char b[256];
    switch (v.type) {
        case Type::null: out->set("null"); break;
        case Type::boolean: out->set(v.boolean ? "true" : "false"); break;
        case Type::number: __mingw_snprintf(b, sizeof b, "%f", v.number), out->set(b); break;
        case Type::string: out->set(v.string->view()); break;
        case Type::array: out->set("array"); break;
        case Type::object: out->set("object"); break;
        default: out->set("");
    }
}

// bool ResponseData::parse(const std::string&): a table or a part of a reply, one JSON value in each line
static void parse_response(Cpu& c) {
    u64 self = c.r[0], functions = *(u64*)self;
    std::string_view text = ((String*)c.r[1])->view();
    auto method = [&](int i) { return ((u64*)functions)[i]; };
    static const u64 parse_array_of = game_symbol("_ZN12ResponseData10parseArrayERKNSt6__ndk16vectorIN8picojson5valueENS0_9allocatorIS3_EEEE");
    guest_call(method(4), self);  // onReadStarted
    bool ok = true;
    for (size_t at = 0; ok && at < text.size();) {
        std::string_view line = text.substr(at, text.find('\n', at) - at);
        at += line.size() + 1;
        if (line.empty()) continue;
        line = line.substr(0, line.find('\0'));
        Value v{};
        Input in{line.data(), line.data() + line.size()};
        parse(v, in);
        ok = false;
        if (v.type == Type::object) ok = guest_call(method(2), self, 0, v.object) & 1;  // parseObject
        else if (v.type == Type::array) ok = guest_call(parse_array_of, self, v.array) & 1;
        destroy(v);
    }
    if (ok) guest_call(method(5), self);  // onReadFinished
    c.r[0] = ok;
}

// ---- for the test

void set_string(void* s, std::string_view text) { ((String*)s)->set(text); }
std::string string_at(const void* s) { return std::string(((String*)s)->view()); }

// The value as text, and whether its trees are in order and balanced.
static int black_height(const Node* n) {
    if (!n) return 1;
    int left = black_height(n->left), right = black_height(n->right);
    if (left != right || (n->left && (n->left->parent != n || n->left->key.view() >= n->key.view())) ||
        (n->right && (n->right->parent != n || n->right->key.view() <= n->key.view())) || (!n->black && ((n->left && !n->left->black) || (n->right && !n->right->black))))
        return -1000;
    return left + n->black;
}
std::string json_text(const void* value) {
    auto& v = *(const Value*)value;
    char b[64];
    std::string r;
    switch (v.type) {
        case Type::null: return "null";
        case Type::boolean: return v.boolean ? "true" : "false";
        case Type::number: snprintf(b, sizeof b, "%a", v.number); return b;
        case Type::string: return "'" + std::string(v.string->view()) + "'";
        case Type::array:
            for (Value* x = v.array->begin; x != v.array->end; x++) r += json_text(x) + ",";
            return "[" + r + "]";
        case Type::object: {
            Tree& t = *v.object;
            auto walk = [&](auto& walk, const Node* n) -> u64 {
                if (!n) return 0;
                u64 count = walk(walk, n->left) + 1;
                r += std::string(n->key.view()) + ":" + json_text(&n->value) + ",";
                return count + walk(walk, n->right);
            };
            const Node* first = t.end();
            while (first->left) first = first->left;
            if (walk(walk, t.root) != t.size || first != t.first || black_height(t.root) < 0 || (t.root && (!t.root->black || t.root->parent != t.end()))) r += "BAD TREE";
            return "{" + r + "}";
        }
    }
    return "?";
}

// ----

const std::vector<Faster>& faster_functions() {
    static const std::vector<Faster> all = with_server_functions(with_list_functions({
        {"_ZN11CommonUtils8StrToIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE", bind("StrToInt", number_of<i32>), 0x68fcacc2739c53b3},
        {"_ZN11CommonUtils8StrToIntEPKc", bind("StrToInt", int_of_text), 0xb5ebf4aaf3de1fec},
        {"_ZN11CommonUtils13StrToLongLongERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE", bind("StrToLongLong", number_of<i64>), 0x094e60abb173c74f},
        {"_ZN11CommonUtils8toNumberIiEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<i32>), 0xd65a740c6977bb67},
        {"_ZN11CommonUtils8toNumberIsEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<i16>), 0x4be9ce46d79dfcf2},
        {"_ZN11CommonUtils8toNumberItEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<u16>), 0x82e194c40b75b14f},
        {"_ZN11CommonUtils8toNumberIjEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<u32>), 0x4148a16646efedb8},
        {"_ZN11CommonUtils8toNumberIlEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<i64>), 0xa118fb82ffd688ca},
        {"_ZN11CommonUtils8toNumberIxEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<i64>), 0xe16a34d6e720479c},
        {"_ZN11CommonUtils8toNumberIyEET_RKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEE", bind("toNumber", number_of<u64>), 0x26e788a38cb008a8},
        {"_ZN11BattleUtils12compDmgFrameENSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEES6_", bind("compDmgFrame", frame_before), 0xae14dd57be945654},
        {"_ZN8picojson5parseIPKcEET_RNS_5valueERKS3_S7_PNSt6__ndk112basic_stringIcNS8_11char_traitsIcEENS8_9allocatorIcEEEE", bind("parse JSON", parse_json), 0x167a6995a140e48b},
        {"_ZN8picojson5parseINSt6__ndk111__wrap_iterIPKcEEEET_RNS_5valueERKS6_SA_PNS1_12basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE", bind("parse JSON", parse_json), 0xac1351cd8f6cd221},
        {"_ZN8picojson5valueD2Ev", bind("~value", destroy_value), 0xfb991dabc417d759},
        {"_ZNK8picojson5value6to_strEv", bind_raw("to_str", value_text), 0xc7e5d0d3d7120306},
        {"_ZN12ResponseData5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE", bind_raw("ResponseData::parse", parse_response, Runs::outside), 0xfba8d3af3778f033},
        {"_ZN2ml2bm6module17transform_locator6update7DefaultERNS1_13UpdateContextE", bind("transform_locator", update_locator_of_particle), 0x20cb9ce3fd1ac0db},
        {"@4045668 paint_frost", bind("paint_frost", paint_frost), 0xec324c24903ef8d4, 1712, 0x2f00e401d10443ff, true},
        {"criCpkTocInfo_GetFileInfoLinearSearch", find_file_in_archive(), 0xd18adb291385efaa},
        {"criCpkTocInfo_GetFileInfoBinarySearch", find_file_in_archive(), 0xca92ef7b653fdd03},  // the same, for sorted ones
    }));
    return all;
}

// void LoginScene::procStateMstLoadWait() reads one of about 500 tables in each frame. This goes on with the
// next ones without drawing a frame for each.
static u64 read_table;  // the original
static void read_tables(u64 scene) {
    u64 loader = *(u64*)(game.base + 0x3a26408);
    double end = seconds() + 0.04;
    do guest_call(read_table, scene);
    while (*(u64*)(loader + 0x38) != loader + 0x48 && seconds() < end);  // the next one is not the end of the list
}

// CommonUtils::StrToFloat, for the numbers in the animations of units. Only plain ones; the original does the rest.
static u64 text_to_float[2];
bool plain_float(std::string_view s, float& x) {
    size_t i = s.starts_with('-'), digits = 0;
    for (bool point = false; i < s.size(); i++) {
        if (s[i] == '.' && !point && digits) point = true;
        else if ((u8)(s[i] - '0') < 10) digits++;
        else return false;
    }
    return digits && s.back() != '.' && std::from_chars(s.data(), s.data() + s.size(), x).ec == std::errc();
}
template <int which> static float float_of(const void* s) {
    float x;
    if (plain_float(which ? std::string_view((const char*)s) : ((const String*)s)->view(), x)) return x;
    guest_call(text_to_float[which], s);
    return cpu().s(0);
}

// All pointers to a function of the game now go to another one: those of calls between its files and those in data.
// Without a function to begin with, because this version has changed it, nothing happens.
void redirect(u64 from, u64 to) {
    if (!from) return;
    bool found = false;
    for (int i = 0; i < game.phnum; i++) {
        struct Segment { u32 type, flags; u64 offset, address, physical, file_size, size, align; };
        auto& s = ((Segment*)game.phdr)[i];
        if (s.type != 1 || !(s.flags & 2)) continue;
        for (u64* p = (u64*)(game.base + s.address); p < (u64*)(game.base + s.address + s.size); p++)
            if (*p == from) *p = to, found = true;
    }
    if (!found) die("The game library has no pointer to %s", describe(from).c_str());
}

u64 original(const Faster& f) {
    if (f.symbol[0] != '@') return known_function(f.symbol, f.code);
    return moved_function(strtoull(f.symbol + 1, nullptr, 16), f.starts_with, f.size, f.code);
}

// The names in the panels of a battle begin one pixel left of the end of the portrait, which is drawn over them.
// A portrait that fills its whole picture hides the first letter. So the names go a little to the right.
static u64 make_name;  // the original: MissionBattleManager::createUnitNameLabelList
static void make_name_beside_portrait(u64 manager, u64 unit, int layer, float x, float y) {
    // For each new wave the game makes the name again where the old one is; that is moved already.
    static std::vector<std::pair<float, float>> moved;
    auto old = std::find_if(moved.begin(), moved.end(), [&](auto& at) { return std::abs(at.first - x) < 1 && std::abs(at.second - y) < 1; });
    if (old == moved.end()) old = moved.insert(old, {x + 3, y});
    guest_call(make_name, manager, unit, layer, old->first, y);
}

// Some monsters of the events that the offline project made again are in no table of names, and the game shows the key of
// the text. Their battles have the names: rows with a monster (xqartN26) and its name (G4L0YIB2).
std::string monster_name(const std::string& monster) {
    static const std::unordered_map<std::string, std::string> names = [] {
        double start = seconds();
        std::unordered_map<std::string, std::string> r;
        auto file = open_asset("rules/event_encounters.json");
        std::string_view text = file ? file->bytes : std::string_view(), number = "\"xqartN26\":\"", name = "\"G4L0YIB2\":\"";
        for (size_t at = 0; (at = text.find(number, at)) != text.npos;) {
            at += number.size();
            std::string_view id = text.substr(at, text.find('"', at) - at);
            size_t from = text.rfind('{', at), to = text.find('}', at);
            std::string_view row = text.substr(from, to - from);
            if (from = row.find(name); from == row.npos) continue;
            from += name.size() - 1;  // the quote
            for (to = from + 1; to < row.size() && row[to] != '"'; to++) to += row[to] == '\\';
            auto s = nlohmann::json::parse(row.substr(from, to + 1 - from), nullptr, false);
            if (s.is_string()) r.try_emplace(std::string(id), s.get<std::string>());
        }
        logf("%zu names of monsters in %.2f s", r.size(), seconds() - start);
        return r;
    }();
    auto i = names.find(monster);
    return i == names.end() ? "" : i->second;
}

static u64 find_text;  // the original: const string* TextManager::getMstText(const string& key)
static const String* text_of_key(u64 manager, const String* key) {
    auto* text = (const String*)guest_call(find_text, manager, key);
    static constexpr std::string_view kMonster = "MST_MONSTER_NAME_";
    if (!key->view().starts_with(kMonster) || (text && text->view() != key->view())) return text;
    static std::mutex lock;
    static std::unordered_map<std::string, String> ours;
    std::lock_guard l(lock);
    auto [i, first] = ours.try_emplace(std::string(key->view()));
    if (first) i->second.set(monster_name(i->first.substr(kMonster.size())));
    return i->second.view().empty() ? text : &i->second;
}

// Between two pages the old one slides out and fades by a step in each frame, and the new one fades and slides in.
// The game waits for that, so it is made three times as fast: 0.25 seconds less for each page.
constexpr int kPagesFaster = 3;
static u64 fade_out, fade_in;  // the originals: GameLayer::fadeOut(int layer, int step) and fadeIn
static u64 slide_time;         // GameUtils::getSlideTime(Vec2 from, Vec2 to) in seconds
// Other parts of the game use these for something else, so the callers count: BaseScene from update to isChangeScene,
// and GameScene from slideInWorkLayer to slideOutFooter.
static u64 page_fades, page_fades_end, page_slides, page_slides_end;

static bool between(u64 caller, u64 from, u64 to) { return caller >= from && caller < to; }
template <u64& original> static void fade_page(Cpu& c) {
    int step = (i32)c.r[2];
    guest_call(original, c.r[0], (i32)c.r[1], between(c.r[30], page_fades, page_fades_end) ? step * kPagesFaster : step);
}
static void page_slide_time(Cpu& c) {
    u64 caller = c.r[30];
    guest_call(slide_time, c.r[0], c.r[1]);
    if (between(caller, page_slides, page_slides_end)) c.s(0, c.s(0) / kPagesFaster);
}

// The "New Record" loop sets the results back to waiting for input (6)
// on every lap. Once Next has begun the slide out (7), that would leave
// an empty page instead of changing to the ranking (8).
static u64 parade_end;
static void parade_animation_ended(u64 scene, u64 player) {
    const int phase = *(int*)(scene + 0x6a8), state = *(int*)(scene + 0x6ac), next = *(int*)(scene + 0x6b0);
    if (player == *(u64*)(scene + 0x6d0) && (state == 7 || state == 8 || (phase == 2 && next == 7))) return;
    guest_call(parade_end, scene, player);
}

// The title of a card on Adventurer Crests leads straight to the missions of its place. The goals of a story mission have the map of
// the area behind them that was chosen on the way through the world, and without one the game crashes. So the mission chooses it.
static u64 show_goals;  // MissionChallengeScene::setParams(mission, ..)
static void show_goals_in_area(Cpu& c) {
    u64 scene = c.r[0];
    guest_run(c, show_goals);
    u64 mission = *(u64*)(scene + 0x5e0);
    if (!mission || !(guest_call(game_symbol("_ZN9WorldUtil17isWorldTypeNormalEi"), *(i32*)(mission + 0x2c)) & 1)) return;
    guest_call(game_symbol("_ZN14AreaMapManager13setSelectAreaEii"), guest_call(game_symbol("_ZN14AreaMapManager6sharedEv")), *(i32*)(mission + 0x30), *(i32*)(mission + 0x34));
}

void use_faster_functions() {
    for (auto& f : faster_functions())
        if (f.avx2 && !__builtin_cpu_supports("avx2")) continue;
        else if (u64 at = original(f)) memcpy((void*)at, (void*)f.address, 8);  // two instructions: call the import, return
        else logf("the game does without our %s", f.symbol);
    read_table = known_function("_ZN10LoginScene20procStateMstLoadWaitEv", 0xee87a16b3a5293cb);
    redirect(read_table, bind("procStateMstLoadWait", read_tables, Runs::outside));
    watch_lists();
    watch_exchanges();
    watch_insignias();
    text_to_float[0] = known_function("_ZN11CommonUtils10StrToFloatERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE", 0xf7555d8ce82eeeeb);
    text_to_float[1] = known_function("_ZN11CommonUtils10StrToFloatEPKc", 0x4f3b3113896cd7de);
    redirect(text_to_float[0], bind("StrToFloat", float_of<0>, Runs::outside));
    redirect(text_to_float[1], bind("StrToFloat", float_of<1>, Runs::outside));
    make_name = game_symbol("_ZN20MissionBattleManager23createUnitNameLabelListEP10PlayerUnitiff");
    redirect(make_name, bind("createUnitNameLabelList", make_name_beside_portrait, Runs::outside));
    find_text = game_symbol("_ZN11TextManager10getMstTextERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE");
    redirect(find_text, bind("getMstText", text_of_key, Runs::outside));
    parade_end = known_function("_ZN23ParadeResultBattleScene15playEndCallbackEPN2ss6PlayerE", 0x5f9c1536232ad434);
    redirect(parade_end, bind("ParadeResultBattleScene::playEndCallback", parade_animation_ended, Runs::outside));
    show_goals = known_function("_ZN21MissionChallengeScene9setParamsEibbb", 0x932632e64e72f58a);
    redirect(show_goals, bind_raw("MissionChallengeScene::setParams", show_goals_in_area, Runs::outside));
    page_fades = game_symbol("_ZN9BaseScene6updateEf");
    page_fades_end = game_symbol("_ZN9BaseScene13isChangeSceneEv") + 0xac;
    fade_out = game_symbol("_ZN9GameLayer7fadeOutEii");
    fade_in = game_symbol("_ZN9GameLayer6fadeInEii");
    redirect(fade_out, bind_raw("fadeOut", fade_page<fade_out>, Runs::outside));
    redirect(fade_in, bind_raw("fadeIn", fade_page<fade_in>, Runs::outside));
    slide_time = game_symbol("_ZN9GameUtils12getSlideTimeERKN7cocos2d4Vec2ES3_");
    page_slides = game_symbol("_ZN9GameScene16slideInWorkLayerEv");
    page_slides_end = game_symbol("_ZN9GameScene21slideInstantOutFooterEv");
    redirect(slide_time, bind_raw("getSlideTime", page_slide_time, Runs::outside));
    watch_archives();
    bind_archives_later();
    find_lost_objects();
    use_fast_png();
    keep_sprite_lists();
}
