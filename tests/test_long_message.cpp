// Long message / code block unit tests (iteration 24.9)
//  - chatfmt::formatRich: fence splitting, exact code text, language tag, preview, bounded segment count, big text as plain block
//  - CodeHighlighter: colors only, never changes the text; bounded work; no crash on odd input
//  - proto Writer::lstr / Reader::lstr: u32 length strings, limits, malformed input
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QTextDocument>
#include <cstdio>
#include <string>

#include "app/ChatFormat.h"
#include "app/CodeTools.h"
#include "Protocol.h"

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static QString pythonScript(int lines) {
    QString s;
    for (int i = 0; i < lines; ++i) {
        s += QString(i % 3 == 0 ? "def f%1(x):" : i % 3 == 1 ? "    if x == %1:  # tab\t\u00e7\u011f" : "        return \"%1  two  spaces\"  ").arg(i);
        s += '\n';
    }
    return s;
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);

    // --- short plain text is not rich
    CHECK(!chatfmt::isRich("merhaba"), "short text rich");
    CHECK(chatfmt::isRich("a\n```\nx\n```\nb"), "fence not rich");
    CHECK(!chatfmt::isRich("only ``` one fence"), "single fence rich");
    CHECK(chatfmt::isRich(QString(chatfmt::kRichChars + 1, 'x')), "long text not rich");

    // --- 1000-line python in a fence: exact code, one code segment, preview 20 lines
    const QString py = pythonScript(1000);
    {
        const QString msg = QString("Bak:\n```python\n") + py + "```\nbitti";
        const auto r = chatfmt::formatRich(msg, "ben");
        CHECK(r.segments.size() == 3, "segments %d", int(r.segments.size()));
        if (r.segments.size() == 3) {
            CHECK(!r.segments[0].code && r.segments[1].code && !r.segments[2].code, "kinds");
            const auto& c = r.segments[1];
            CHECK(c.lang == "python", "lang '%s'", qPrintable(c.lang));
            QString want = py; want.chop(1);   // the line break before the closing fence is not code
            CHECK(c.text == want, "code text not exact (%d vs %d)", int(c.text.size()), int(want.size()));
            CHECK(c.lines == 1000, "lines %d", c.lines);
            CHECK(c.preview.count('\n') == chatfmt::kPreviewLines - 1, "preview lines %d", int(c.preview.count('\n') + 1));
            CHECK(c.text.contains('\t') && c.text.contains("two  spaces\"  "), "whitespace lost");
            CHECK(!r.linkHtml.contains("def f"), "code leaked into link html");
        }
    }
    // --- leading/trailing whitespace, blank lines, backslashes, angle brackets and backticks inside code
    {
        const QString code = "  \n\tfoo <b>x</b> \\n `tick` ${HOME}\n\n   \n  last  ";
        const auto r = chatfmt::formatRich("```\n" + code + "\n```", "ben");
        CHECK(r.segments.size() == 1 && r.segments[0].code, "single code segment");
        if (!r.segments.isEmpty()) CHECK(r.segments[0].text == code, "special code not exact");
    }
    // --- unmatched fence stays ordinary text
    {
        const auto r = chatfmt::formatRich(QString(chatfmt::kRichChars + 10, 'a') + "\n``` x", "ben");
        bool anyCode = false;
        for (const auto& s : r.segments) anyCode |= s.code && !s.plain;
        CHECK(!anyCode, "unmatched fence made a code block");
    }
    // --- 5000-line log without fence: one plain block, nothing lost
    {
        QString log;
        for (int i = 0; i < 5000; ++i) log += QString("2026-01-01 12:00:%1 INFO  worker %2 ok\n").arg(i % 60, 2, 10, QChar('0')).arg(i);
        const auto r = chatfmt::formatRich(log, "ben");
        CHECK(r.segments.size() == 1 && r.segments[0].code && r.segments[0].plain, "log not one plain block");
        if (!r.segments.isEmpty()) CHECK(r.segments[0].text == log && r.segments[0].lines == 5001, "log text/lines %d", r.segments[0].lines);
    }
    // --- segment count bounded
    {
        QString m;
        for (int i = 0; i < 500; ++i) m += "t\n```\nc" + QString::number(i) + "\n```\n";
        const auto r = chatfmt::formatRich(m, "ben");
        CHECK(r.segments.size() <= chatfmt::kMaxSegments, "segments unbounded: %d", int(r.segments.size()));
    }
    // --- 2000-line C++ and RTL/emoji text round trip in a code block
    {
        QString cpp;
        for (int i = 0; i < 2000; ++i) cpp += QString("    int v%1 = %1; // \u05e9\u05dc\u05d5\u05dd \U0001F600\n").arg(i);
        const auto r = chatfmt::formatRich("```cpp\n" + cpp + "```", "ben");
        CHECK(r.segments.size() == 1 && r.segments[0].text + "\n" == cpp, "cpp round trip");
    }
    // --- language canonicalization
    CHECK(chatfmt::canonicalLanguage("PY") == "python" && chatfmt::canonicalLanguage("ps1") == "powershell" &&
          chatfmt::canonicalLanguage("html").isEmpty() && chatfmt::canonicalLanguage("yml") == "yaml", "canonicalLanguage");

    // --- highlighter: text never changes; bounded time; no crash on odd input
    {
        QTextDocument doc;
        doc.setPlainText(py);
        auto* h = new CodeHighlighter(&doc);
        QElapsedTimer t; t.start();
        h->configure("python", Qt::blue, Qt::green, Qt::gray, Qt::red);
        const qint64 ms = t.elapsed();
        CHECK(doc.toPlainText() == py, "highlighter changed text");
        CHECK(ms < 2000, "highlight 1000 lines took %lld ms", ms);
        std::printf("highlight 1000 lines python: %lld ms\n", ms);
        const char* langs[] = {"python", "c", "cpp", "rust", "javascript", "typescript", "powershell", "bash", "json", "yaml", "none"};
        const QString odd = "\"unterminated\n'''open\n/* open\n`tpl\n<# x\n$ {\n\\\n#include <x>\n- a: 'b'\n{\"k\": [1,2.5e3]}\n" + QString(3000, 'x') + "\n";
        for (const char* l : langs) {
            QTextDocument d2;
            d2.setPlainText(odd);
            auto* h2 = new CodeHighlighter(&d2);
            h2->configure(l, Qt::blue, Qt::green, Qt::gray, Qt::red);
            CHECK(d2.toPlainText() == odd, "odd text changed (%s)", l);
        }
        QTextDocument big;
        big.setPlainText(QString(CodeHighlighter::kMaxHighlightChars + 10, 'a'));
        auto* h3 = new CodeHighlighter(&big);
        QElapsedTimer t3; t3.start();
        h3->configure("python", Qt::blue, Qt::green, Qt::gray, Qt::red);
        CHECK(t3.elapsed() < 500, "huge block was not skipped (%lld ms)", t3.elapsed());
    }

    // --- protocol: u32 length strings
    {
        proto::Writer w;
        const std::string big(300000, 'z');
        w.lstr(big);
        proto::Reader r(w.buf.data(), w.buf.size());
        CHECK(r.lstr(proto::kMaxChatBytes * 2) == big && r.ok(), "lstr round trip");
        proto::Reader r2(w.buf.data(), w.buf.size());
        r2.lstr(1000);
        CHECK(!r2.ok(), "lstr over cap accepted");
        proto::Writer w2;
        w2.u32(0xFFFFFFFFu);
        w2.u8(1);
        proto::Reader r3(w2.buf.data(), w2.buf.size());
        r3.lstr(proto::kMaxChatBytes * 2);
        CHECK(!r3.ok(), "lstr with huge length accepted");
        proto::Reader r4(w.buf.data(), 10);   // cut frame
        r4.lstr(proto::kMaxChatBytes * 2);
        CHECK(!r4.ok(), "truncated lstr accepted");
    }

    if (g_fail) { std::printf("%d failures\n", g_fail); return 1; }
    std::printf("test_long_message: OK\n");
    return 0;
}
