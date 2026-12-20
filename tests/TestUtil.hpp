// Tiny dependency-free test harness (no gtest needed so the core builds anywhere).
#pragma once

#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace t {

struct Case {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}
inline int& failures() {
    static int n = 0;
    return n;
}
inline int& checks() {
    static int n = 0;
    return n;
}

struct Reg {
    Reg(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

template <class T>
std::string show(T const& v) {
    if constexpr (std::is_same_v<T, std::string>) {
        return "\"" + v + "\"";
    } else if constexpr (std::is_same_v<T, bool>) {
        return v ? "true" : "false";
    } else if constexpr (std::is_enum_v<T>) {
        return std::to_string(static_cast<long long>(v));
    } else if constexpr (std::is_arithmetic_v<T>) {
        std::ostringstream o;
        o << +v;
        return o.str();
    } else {
        return "?";
    }
}

inline std::string show(const char* v) { return std::string("\"") + v + "\""; }

}  // namespace t

#define TEST(name)                                         \
    static void test_##name();                             \
    static ::t::Reg reg_##name(#name, test_##name);        \
    static void test_##name()

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++::t::checks();                                                                 \
        if (!(cond)) {                                                                   \
            ++::t::failures();                                                           \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                                \
    } while (0)

#define CHECK_MSG(cond, msg)                                                                         \
    do {                                                                                             \
        ++::t::checks();                                                                             \
        if (!(cond)) {                                                                               \
            ++::t::failures();                                                                       \
            std::fprintf(stderr, "  FAIL %s:%d: %s  [%s]\n", __FILE__, __LINE__, #cond,              \
                         std::string(msg).c_str());                                                  \
        }                                                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                                                               \
    do {                                                                                             \
        ++::t::checks();                                                                             \
        auto&& va_ = (a);                                                                            \
        auto&& vb_ = (b);                                                                            \
        if (!(va_ == vb_)) {                                                                         \
            ++::t::failures();                                                                       \
            std::fprintf(stderr, "  FAIL %s:%d: %s == %s   (%s vs %s)\n", __FILE__, __LINE__, #a,    \
                         #b, ::t::show(va_).c_str(), ::t::show(vb_).c_str());                        \
        }                                                                                            \
    } while (0)

#define CHECK_CONTAINS(haystack, needle)                                                             \
    do {                                                                                             \
        ++::t::checks();                                                                             \
        std::string h_ = (haystack);                                                                 \
        std::string n_ = (needle);                                                                   \
        if (h_.find(n_) == std::string::npos) {                                                      \
            ++::t::failures();                                                                       \
            std::fprintf(stderr, "  FAIL %s:%d: \"%s\" does not contain \"%s\"\n", __FILE__,         \
                         __LINE__, h_.c_str(), n_.c_str());                                          \
        }                                                                                            \
    } while (0)
