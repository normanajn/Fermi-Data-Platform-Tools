// json.cpp - Boost.JSON helpers.
#include "json.hpp"

#include <fdp/error.hpp>

#include <sstream>

namespace fdp::json {

bj::value parse(const std::string &text, const std::string &what) {
    boost::system::error_code ec;
    bj::value v = bj::parse(text, ec);
    if (ec) {
        std::string head = text.substr(0, 200);
        throw Error(ErrorCode::Server, what + ": invalid JSON (" + ec.message() + "): " + head);
    }
    return v;
}

std::string get_string(const bj::object &o, const char *key, const std::string &dflt) {
    auto it = o.find(key);
    if (it == o.end() || it->value().is_null()) return dflt;
    if (it->value().is_string()) return std::string(it->value().as_string().data(), it->value().as_string().size());
    return bj::serialize(it->value());
}

std::int64_t get_int(const bj::object &o, const char *key, std::int64_t dflt) {
    auto it = o.find(key);
    if (it == o.end()) return dflt;
    const auto &v = it->value();
    if (v.is_int64()) return v.as_int64();
    if (v.is_uint64()) return static_cast<std::int64_t>(v.as_uint64());
    if (v.is_double()) return static_cast<std::int64_t>(v.as_double());
    if (v.is_string()) {
        try {
            return std::stoll(std::string(v.as_string().data(), v.as_string().size()));
        } catch (...) {
            return dflt;
        }
    }
    return dflt;
}

bool get_bool(const bj::object &o, const char *key, bool dflt) {
    auto it = o.find(key);
    if (it == o.end() || !it->value().is_bool()) return dflt;
    return it->value().as_bool();
}

std::vector<std::string> get_string_list(const bj::object &o, const char *key) {
    std::vector<std::string> out;
    auto it = o.find(key);
    if (it == o.end()) return out;
    if (it->value().is_string()) {
        out.emplace_back(it->value().as_string().data(), it->value().as_string().size());
    } else if (it->value().is_array()) {
        for (const auto &e : it->value().as_array())
            if (e.is_string()) out.emplace_back(e.as_string().data(), e.as_string().size());
    }
    return out;
}

std::string serialize(const bj::value &v) { return bj::serialize(v); }

static void pretty_impl(std::ostream &os, const bj::value &v, int indent) {
    std::string pad(static_cast<size_t>(indent), ' ');
    switch (v.kind()) {
    case bj::kind::object: {
        const auto &o = v.get_object();
        if (o.empty()) {
            os << "{}";
            return;
        }
        os << "{\n";
        bool first = true;
        for (const auto &kv : o) {
            if (!first) os << ",\n";
            first = false;
            os << pad << "  " << bj::serialize(bj::value(kv.key())) << ": ";
            pretty_impl(os, kv.value(), indent + 2);
        }
        os << "\n" << pad << "}";
        return;
    }
    case bj::kind::array: {
        const auto &a = v.get_array();
        if (a.empty()) {
            os << "[]";
            return;
        }
        os << "[\n";
        bool first = true;
        for (const auto &e : a) {
            if (!first) os << ",\n";
            first = false;
            os << pad << "  ";
            pretty_impl(os, e, indent + 2);
        }
        os << "\n" << pad << "]";
        return;
    }
    default:
        os << bj::serialize(v);
    }
}

std::string pretty(const bj::value &v) {
    std::ostringstream os;
    pretty_impl(os, v, 0);
    return os.str();
}

}  // namespace fdp::json
