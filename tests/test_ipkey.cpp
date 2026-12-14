// Limiter key (iteration 19, AUD-NET-002): IPv6 reduced to /64, IPv4 unchanged. No network.
#include "IpKey.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

int main() {
    CHECK(limiterKey("203.0.113.7") == "203.0.113.7");
    CHECK(limiterKey("?") == "?");
    CHECK(limiterKey("2001:db8:1:2:aaaa:bbbb:cccc:dddd") == "2001:db8:1:2::/64");
    CHECK(limiterKey("2001:db8:1:2:1:2:3:4") == limiterKey("2001:db8:1:2:ffff:ffff:ffff:ffff"));   // same /64
    CHECK(limiterKey("2001:db8:1:2::1") == limiterKey("2001:db8:1:2:9::"));
    CHECK(limiterKey("2001:db8:1:3::1") != limiterKey("2001:db8:1:2::1"));                          // different /64
    CHECK(limiterKey("::1") == "::/64");
    CHECK(limiterKey("zz:zz") == "zz:zz");                                                          // unparseable: unchanged
    if (g_fail) { std::printf("%d checks failed\n", g_fail); return 1; }
    std::printf("ALL CHECKS PASSED\n");
    return 0;
}
