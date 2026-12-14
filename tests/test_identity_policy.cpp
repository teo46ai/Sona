// New identity policy (server/src/IdentityPolicy.h): unit test without Qt.
#include "IdentityPolicy.h"

#include <cstdio>
#include <string>

static int g_fail = 0;
static std::string u(const char8_t* s) { return reinterpret_cast<const char*>(s); }
static void expect(const char8_t* name, bool ok, const char* what) {
    if (identity::check(u(name)).empty() == ok) return;
    std::printf("FAIL %s: %s\n", what, ok ? "reddedildi" : "accepted");
    ++g_fail;
}
static void same(const char8_t* a, const char8_t* b, bool equal, const char* what) {
    if ((identity::skeleton(u(a)) == identity::skeleton(u(b))) == equal) return;
    std::printf("FAIL %s\n", what);
    ++g_fail;
}

int main() {
    for (const char8_t* n : {u8"Ali Veli", u8"Şükrü_İğne", u8"Zoë", u8"Zoe\u0308", u8"Владимир", u8"Ελένη", u8"محمد",
                             u8"می\u200Cخواهم", u8"क्\u200Dष", u8"क्\u200C", u8"नमस्ते", u8"বাংলা", u8"தமிழ்", u8"తెలుగు",
                             u8"ગુજરાતી", u8"ภาษาไทย", u8"王小明", u8"さくら", u8"민준", u8"山\u3000田", u8"𝔘𝔫𝔦",
                             u8"a👨\u200D👩\u200D👧", u8"❤\uFE0F", u8"1\uFE0F\u20E3", u8"🏴\U000E0067\U000E0062\U000E007F",
                             u8"葛\U000E0100"})
        expect(n, true, reinterpret_cast<const char*>(n));
    int i = 0;
    for (const char8_t* n : {u8"ab\u202Ecd", u8"\u202Aali", u8"ali\u2066", u8"ali\u200F", u8"a\u061Cb", u8"al\u200Bi",
                             u8"al\u00ADi", u8"ali\u200C", u8"a\u200Dli", u8"\u200Dمحمد", u8"می\u200C\u200Cخ",
                             u8"محمد\u200C", u8"Ali\u00A0Veli", u8"ali\u3164", u8"\uFEFFali", u8"ali\uFE0F",
                             u8"ali\U000E0041", u8"a\u2800", u8"a\u034Fb", u8"a\u0085", u8"\u3000ali", u8"a\uE000"}) {
        char label[16];
        std::snprintf(label, sizeof label, "red #%d", i++);
        expect(n, false, label);
    }
    if (identity::check("\xC0\xAF").empty() || identity::check("\xED\xA0\x80").empty()) {
        std::printf("FAIL broken UTF-8 accepted\n");
        ++g_fail;
    }
    same(u8"Zoë", u8"Zoe\u0308", true, "NFC/NFD did not collide");
    same(u8"한글", u8"\u1112\u1161\u11AB\u1100\u1173\u11AF", true, "Hangul NFC/NFD did not collide");
    same(u8"q\u0323\u0307", u8"q\u0307\u0323", true, "combining mark order");
    same(u8"Şule", u8"şule", true, "non-ASCII upper/lower case");
    same(u8"ali", u8"\u0430li", true, "Kiril а / Latin a");
    same(u8"Ali", u8"Ａｌｉ", true, "full width");
    same(u8"Zoe", u8"Zoë", false, "different name collided");
    same(u8"Işık", u8"Isik", false, "the ı/i distinction was lost");
    same(u8"Марк", u8"Mark", false, "Cyrillic name collided with a Latin name");
    std::printf(g_fail ? "%d ERRORS\n" : "DONE\n", g_fail);
    return g_fail ? 1 : 0;
}
