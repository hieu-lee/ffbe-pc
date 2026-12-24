// SharedPreferences of the app, in Android's own XML files so that saves stay exchangeable.
#pragma once
#include <map>
#include <mutex>
#include <string>

class Preferences {
public:
    struct Value { char type; std::string text; };  // s string, i int, l long, f float, b boolean

    static Preferences& store(const std::string& name);
    static void flush_all();  // writes everything that is still waiting

    bool get(const std::string& key, Value& out);
    std::string text(const std::string& key, const std::string& otherwise);
    double number(const std::string& key, double otherwise);
    void set(const std::string& key, char type, const std::string& text);
    void remove(const std::string& key);
    void merge(const std::string& xml, bool (*wanted)(const std::string& key));  // takes values of another store
    void remove_if(bool (*unwanted)(const std::string& key));
    void flush();

private:
    explicit Preferences(const std::string& name);
    static std::map<std::string, Value> parse(const std::string& xml);
    std::mutex lock_, write_lock_;
    std::wstring path_;
    std::map<std::string, Value> values_;
    bool dirty_ = false;
};
