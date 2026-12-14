// .sona connection descriptor parser: accepted forms and every rejection rule.
#include "app/ConnectionFile.h"

#include <cstdio>

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++fails; } } while (0)

using connfile::Error;

static const QByteArray kFp(64, 'a');

static QByteArray doc(const QByteArray& host = "203.0.113.7", const QByteArray& port = "7777", const QByteArray& extra = {}) {
    return "{\"format\":\"sona-connection\",\"version\":1,\"name\":\"My Server\",\"host\":\"" + host + "\",\"port\":" + port +
           ",\"trust\":\"pin\",\"fingerprint\":\"" + kFp + "\"" + extra + "}";
}
static Error err(const QByteArray& d) {
    connfile::Info i;
    return connfile::parse(d, i);
}

int main() {
    connfile::Info i;
    CHECK(connfile::parse(doc(), i) == Error::None);
    CHECK(i.name == "My Server" && i.host == "203.0.113.7" && i.port == 7777 && i.fingerprint == kFp);
    CHECK(connfile::addressText(i) == "203.0.113.7");
    CHECK(connfile::parse(doc("2001:db8::5", "9000"), i) == Error::None && connfile::addressText(i) == "[2001:db8::5]:9000");
    CHECK(connfile::parse(doc("sona.example.com", "443"), i) == Error::None && connfile::addressText(i) == "sona.example.com:443");
    CHECK(connfile::parse("{\"format\":\"sona-connection\",\"version\":1,\"name\":\"Ünlü \\\"A\\\"\",\"host\":\"a.example\",\"port\":1,\"trust\":\"ca\"}", i)
          == Error::None && i.fingerprint.isEmpty());

    // size, encoding, syntax
    CHECK(err("") == Error::Invalid);
    CHECK(err(doc() + QByteArray(connfile::kMaxBytes, ' ')) == Error::Invalid);
    CHECK(err("\xff\xfe") == Error::Invalid);
    CHECK(err(doc().replace("My Server", "\xc3")) == Error::Invalid);
    CHECK(err("[]") == Error::Invalid);
    CHECK(err(doc() + "x") == Error::Invalid);
    CHECK(err(doc().left(doc().size() - 1)) == Error::Invalid);
    CHECK(err(doc("a.example", "1", ",\"cmd\":{\"run\":1}")) == Error::Invalid);
    // duplicate and unknown fields
    CHECK(err(doc("a.example", "1", ",\"fingerprint\":\"" + QByteArray(64, 'b') + "\"")) == Error::Invalid);
    CHECK(err(doc("a.example", "1", ",\"host\":\"evil.example\"")) == Error::Invalid);
    CHECK(err(doc("a.example", "1", ",\"password\":\"x\"")) == Error::Invalid);
    CHECK(err(doc("a.example", "1", ",\"insecure\":1")) == Error::Invalid);
    // control and bidirectional characters
    CHECK(err(doc().replace("My Server", "My\nServer")) == Error::Invalid);
    CHECK(err(doc().replace("My Server", "My\xe2\x80\xaeServer")) == Error::Invalid);
    CHECK(err(doc().replace("My Server", "My\\u0000Server")) == Error::Invalid);
    // host and port
    for (const char* h : {"", "a b", "a/b", "-a.example", "a..example", "1.2.3", "999.1.1.1", "[::1]", "::zz", "user@host", "a.example:80"})
        CHECK(err(doc(h)) == Error::Invalid);
    for (const char* p : {"0", "65536", "-1", "1.5", "\"7777\"", "99999999999"}) CHECK(err(doc("a.example", p)) == Error::Invalid);
    // trust
    CHECK(err(doc().replace("\"pin\"", "\"off\"")) == Error::Invalid);
    CHECK(err(doc().replace("\"pin\"", "\"ca\"")) == Error::Invalid);               // a pin must not be ignored silently
    CHECK(err(doc().replace(kFp, kFp.left(63))) == Error::Invalid);
    CHECK(err(doc().replace(kFp, kFp.left(63) + "g")) == Error::Invalid);
    CHECK(err(doc().replace("\"version\":1", "\"version\":2")) == Error::Version);
    CHECK(err(doc().replace("sona-connection", "other")) == Error::Invalid);

    std::printf(fails ? "TEST FAILED (%d)\n" : "TEST PASSED\n", fails);
    return fails ? 1 : 0;
}
