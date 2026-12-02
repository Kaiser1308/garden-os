#include "StopDebounce.h"
#include <cassert>
#include <cstdio>
using namespace garden;
#define PASS(n) std::printf("PASS %s\n", n)
static uint32_t g_now = 0;
static uint32_t fakeNow() { return g_now; }
struct Pin : StopSampler { bool high = true; bool healthy() override { return high; } };

static void assert_on_first_low_sample() {
    Pin p; DebouncedStop s(p, fakeNow); g_now = 0;
    p.high = true; assert(!s.asserted());
    g_now = 5; p.high = false; assert(s.asserted());
    PASS("assert_on_first_low_sample");
}
static void release_needs_50ms_continuous_high() {
    Pin p; DebouncedStop s(p, fakeNow); g_now = 100; p.high = false; assert(s.asserted());
    g_now = 110; p.high = true; assert(s.asserted());   // window starts
    g_now = 159; assert(s.asserted());                  // 49 ms
    g_now = 160; assert(!s.asserted());                 // 50 ms
    PASS("release_needs_50ms_continuous_high");
}
static void chatter_resets_release_window() {
    Pin p; DebouncedStop s(p, fakeNow); g_now = 0; p.high = false; assert(s.asserted());
    for (uint32_t t = 10; t <= 1000; t += 10) { g_now = t; p.high = ((t / 10) % 2) == 0; assert(s.asserted()); }
    assert(s.chatter() > 0);
    g_now = 1005; p.high = false; assert(s.asserted());  // chatter restarts the window
    g_now = 1010; p.high = true; assert(s.asserted());
    g_now = 1059; assert(s.asserted());
    g_now = 1060; assert(!s.asserted());
    PASS("chatter_resets_release_window");
}
static void first_sample_decides_initial_state() {
    { Pin p; DebouncedStop s(p, fakeNow); g_now = 0; p.high = false; assert(s.asserted()); }
    { Pin p; DebouncedStop s(p, fakeNow); g_now = 0; p.high = true; assert(!s.asserted()); g_now = 1; assert(!s.asserted()); }
    PASS("first_sample_decides_initial_state");
}
static void wrapping_millis() {
    Pin p; DebouncedStop s(p, fakeNow); g_now = 0xFFFFFFF0u; p.high = false; assert(s.asserted());
    g_now = 0xFFFFFFF5u; p.high = true; assert(s.asserted());
    g_now = 0xFFFFFFF5u + 49; assert(s.asserted());
    g_now = 0xFFFFFFF5u + 50; assert(!s.asserted());
    PASS("wrapping_millis");
}
int main() {
    assert_on_first_low_sample(); release_needs_50ms_continuous_high(); chatter_resets_release_window();
    first_sample_decides_initial_state(); wrapping_millis();
    return 0;
}
