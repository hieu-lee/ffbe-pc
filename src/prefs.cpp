#include "prefs.h"

#include <windows.h>

#include <thread>

#include "guest.h"
#include "host.h"
#include "libc.h"

static std::string escape(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
        case '&': r += "&amp;"; break;
        case '<': r += "&lt;"; break;
        case '>': r += "&gt;"; break;
        case '"': r += "&quot;"; break;
        case '\'': r += "&apos;"; break;
        case '\n': r += "&#10;"; break;
        case '\r': r += "&#13;"; break;
        case '\t': r += "&#9;"; break;
        default: r += c;
        }
    }
    return r;
}

static std::string unescape(std::string_view s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        size_t end = s[i] == '&' ? s.find(';', i) : s.npos;
        if (end == s.npos) { r += s[i]; continue; }
        std::string_view e = s.substr(i + 1, end - i - 1);
        if (e == "amp") r += '&';
        else if (e == "lt") r += '<';
        else if (e == "gt") r += '>';
        else if (e == "quot") r += '"';
        else if (e == "apos") r += '\'';
        else if (e.starts_with('#')) {
            char b[4];
            std::string digits(e.substr(e.starts_with("#x") ? 2 : 1));
            int n = encode_utf8((u32)strtoul(digits.c_str(), nullptr, e.starts_with("#x") ? 16 : 10), b);
            if (n > 0) r.append(b, n);
        }
        i = end;
    }
    return r;
}

static std::map<std::string, Preferences*> stores;
static std::mutex stores_lock;

Preferences& Preferences::store(const std::string& name) {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            for (;;) {
                Sleep(500);
                flush_all();
            }
        }).detach();
    });
    std::lock_guard l(stores_lock);
    auto& p = stores[name];
    if (!p) p = new Preferences(name);
    return *p;
}

void Preferences::flush_all() {
    std::vector<Preferences*> all;
    {
        std::lock_guard l(stores_lock);
        for (auto& [n, p] : stores) all.push_back(p);
    }
    for (auto* p : all) p->flush();
}

Preferences::Preferences(const std::string& name) : path_(data_dir + L"\\shared_prefs\\" + wide(name) + L".xml") {
    make_parents(path_);
    std::string x;
    if (read_file(path_, x)) values_ = parse(x);
}

std::map<std::string, Preferences::Value> Preferences::parse(const std::string& x) {
    std::map<std::string, Value> values;
    static const std::pair<const char*, char> kinds[] = {{"<string ", 's'}, {"<int ", 'i'}, {"<long ", 'l'}, {"<float ", 'f'}, {"<boolean ", 'b'}};
    for (size_t at = x.find('<'); at != x.npos; at = x.find('<', at + 1)) {
        for (auto& [tag, type] : kinds) {
            if (x.compare(at, strlen(tag), tag)) continue;
            size_t close = x.find('>', at);
            auto attribute = [&](const char* a) -> std::string {
                size_t b = x.find(a, at);
                if (b == x.npos || b > close) return {};
                b += strlen(a);
                return unescape(std::string_view(x).substr(b, x.find('"', b) - b));
            };
            std::string key = attribute("name=\"");
            if (type != 's') values[key] = {type, attribute("value=\"")};
            else if (x[close - 1] == '/') values[key] = {'s', ""};
            else {
                size_t end = x.find("</string>", close);
                values[key] = {'s', unescape(std::string_view(x).substr(close + 1, end - close - 1))};
                at = end;
            }
            break;
        }
    }
    return values;
}

bool Preferences::get(const std::string& key, Value& out) {
    std::lock_guard l(lock_);
    auto i = values_.find(key);
    if (i == values_.end()) return false;
    out = i->second;
    return true;
}
std::string Preferences::text(const std::string& key, const std::string& otherwise) {
    Value v;
    return get(key, v) ? v.text : otherwise;
}
double Preferences::number(const std::string& key, double otherwise) {
    Value v;
    if (!get(key, v)) return otherwise;
    return v.text == "true" ? 1 : v.text == "false" ? 0 : atof(v.text.c_str());
}

void Preferences::set(const std::string& key, char type, const std::string& text) {
    std::lock_guard l(lock_);
    auto& v = values_[key];
    if (v.type == type && v.text == text) return;
    v = {type, text};
    dirty_ = true;
}
void Preferences::remove(const std::string& key) {
    std::lock_guard l(lock_);
    dirty_ |= values_.erase(key) > 0;
}

void Preferences::merge(const std::string& xml, bool (*wanted)(const std::string&)) {
    auto other = parse(xml);
    std::lock_guard l(lock_);
    for (auto& [key, v] : other)
        if (wanted(key)) values_[key] = v, dirty_ = true;
}

void Preferences::remove_if(bool (*unwanted)(const std::string&)) {
    std::lock_guard l(lock_);
    dirty_ |= std::erase_if(values_, [&](auto& v) { return unwanted(v.first); }) > 0;
}

void Preferences::flush() {
    std::lock_guard w(write_lock_);
    std::string x = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n";
    {
        std::lock_guard l(lock_);
        if (!dirty_) return;
        dirty_ = false;
        for (auto& [key, v] : values_) {
            if (v.type == 's') x += "    <string name=\"" + escape(key) + "\">" + escape(v.text) + "</string>\n";
            else {
                const char* tag = v.type == 'i' ? "int" : v.type == 'l' ? "long" : v.type == 'f' ? "float" : "boolean";
                x += std::string("    <") + tag + " name=\"" + escape(key) + "\" value=\"" + escape(v.text) + "\" />\n";
            }
        }
    }
    x += "</map>\n";
    if (!write_file_atomic(path_, x)) {
        logf("cannot write %s", narrow(path_).c_str());
        std::lock_guard l(lock_);
        dirty_ = true;
    }
}
