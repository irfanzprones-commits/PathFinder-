#include "TestUtil.hpp"

#include <chrono>
#include <cstring>
#include <exception>

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int ran = 0, failedCases = 0;
    for (auto& c : t::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        int before = t::failures();
        auto t0 = std::chrono::steady_clock::now();
        try {
            c.fn();
        } catch (std::exception const& e) {
            ++t::failures();
            std::fprintf(stderr, "  FAIL %s: exception: %s\n", c.name, e.what());
        } catch (...) {
            ++t::failures();
            std::fprintf(stderr, "  FAIL %s: unknown exception\n", c.name);
        }
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++ran;
        bool ok = t::failures() == before;
        if (!ok) ++failedCases;
        std::printf("%s %-58s %8.1f ms\n", ok ? "ok  " : "FAIL", c.name, ms);
        std::fflush(stdout);
    }
    std::printf("\n%d test(s), %d failed, %d check(s)\n", ran, failedCases, t::checks());
    return failedCases ? 1 : 0;
}
