// bearer_env.cpp - see bearer_env.hpp.
#include "bearer_env.hpp"

#include "util.hpp"

#include <cstdlib>
#include <map>
#include <mutex>

namespace fdp::bearer_env {

namespace {

struct Saved {
    std::string user;   // value before libfdp changed it
    std::string ours;   // value libfdp set ("" = unset)
};

std::mutex g_mutex;
std::map<std::string, Saved> g_saved;

void put(const char *name, const std::string &value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());   // an empty value removes the variable
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

std::string user_value_locked(const char *name) {
    std::string now = util::getenv_str(name);
    auto it = g_saved.find(name);
    // Changed since by someone else: that is the user's value now.
    return it != g_saved.end() && now == it->second.ours ? it->second.user : now;
}

void set_locked(const char *name, const std::string &value) {
    g_saved[name] = {user_value_locked(name), value};
    if (util::getenv_str(name) != value) put(name, value);
}

}  // namespace

std::string user_value(const char *name) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return user_value_locked(name);
}

void select_file(const std::string &token_file) {
    std::lock_guard<std::mutex> lock(g_mutex);
    set_locked("BEARER_TOKEN", "");
    set_locked("BEARER_TOKEN_FILE", token_file);
}

void select_user() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const char *name : {"BEARER_TOKEN", "BEARER_TOKEN_FILE"}) {
        std::string v = user_value_locked(name);
        if (util::getenv_str(name) != v) put(name, v);
        g_saved.erase(name);
    }
}

}  // namespace fdp::bearer_env
