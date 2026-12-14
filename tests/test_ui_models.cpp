// Interface model regression test (iteration 7)
//  - KeyedListModel: for random list sequences, the emitted row signals (insert/remove/move/change) applied to a shadow list
//    must give exactly the model and the target list; an unchanged list must give no signal;
//    when only one item changes a single dataChanged (no reset / bulk rebuild).
//  - ChatModel: append adds only one row (no reset); setReaders emits dataChanged only for changed rows.
//  - Time limit for a 10,000 item list diff (must not block the main thread).
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <algorithm>
#include <cstdio>
#include <random>

#include "app/ChatFormat.h"
#include "app/Models.h"

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("HATA %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace {
QVariantMap user(int id, const QString& name, bool muted = false) {
    return {{"userId", id}, {"name", name}, {"muted", muted}};
}

// Listens to model signals and applies them to the shadow list
struct Shadow {
    QVariantList rows;
    int inserts = 0, removes = 0, moves = 0, changes = 0, resets = 0;
    void attach(KeyedListModel& m) {
        rows = m.list();
        QObject::connect(&m, &QAbstractItemModel::rowsInserted, [this, &m](const QModelIndex&, int f, int l) {
            for (int i = f; i <= l; ++i) rows.insert(i, m.data(m.index(i), Qt::UserRole + 1));
            inserts += l - f + 1;
        });
        QObject::connect(&m, &QAbstractItemModel::rowsRemoved, [this](const QModelIndex&, int f, int l) {
            for (int i = l; i >= f; --i) rows.removeAt(i);
            removes += l - f + 1;
        });
        QObject::connect(&m, &QAbstractItemModel::rowsMoved, [this](const QModelIndex&, int f, int, const QModelIndex&, int to) {
            // single row move: 'to' is the target by indexes BEFORE the move
            const QVariant v = rows.takeAt(f);
            rows.insert(to > f ? to - 1 : to, v);
            ++moves;
        });
        QObject::connect(&m, &QAbstractItemModel::dataChanged, [this, &m](const QModelIndex& a, const QModelIndex& b) {
            for (int i = a.row(); i <= b.row(); ++i) rows[i] = m.data(m.index(i), Qt::UserRole + 1);
            changes += b.row() - a.row() + 1;
        });
        QObject::connect(&m, &QAbstractItemModel::modelReset, [this, &m] { rows = m.list(); ++resets; });
    }
    void clear() { inserts = removes = moves = changes = resets = 0; }
};

void testKeyedRandom() {
    KeyedListModel m(QStringLiteral("userId"));
    Shadow sh;
    sh.attach(m);
    auto* rng = QRandomGenerator::global();
    QVector<int> pool;
    for (int i = 0; i < 60; ++i) pool << i;
    for (int round = 0; round < 3000; ++round) {
        // random subset, random order (name sort change = move), random state change
        QVariantList next;
        QVector<int> ids = pool;
        std::shuffle(ids.begin(), ids.end(), std::mt19937(rng->generate()));
        const int n = int(rng->bounded(0, 40));
        for (int k = 0; k < n; ++k) next << user(ids[k], QStringLiteral("u%1").arg(ids[k]), rng->bounded(4) == 0);
        if (round % 5 == 0) {   // most updates are small changes: keep the previous list almost intact
            next = m.list();
            if (!next.isEmpty()) {
                const int j = int(rng->bounded(qsizetype(next.size())));
                QVariantMap u = next[j].toMap();
                u["muted"] = !u["muted"].toBool();
                next[j] = u;
            }
        }
        m.setList(next);
        CHECK(m.list() == next, "round %d: model list differs from the target", round);
        CHECK(sh.rows == next, "round %d: shadow list built from signals differs from the target", round);
        CHECK(m.rowCount() == next.size(), "round %d: row count", round);
    }
    CHECK(sh.resets == 0, "the reset signal must not be used (%d)", sh.resets);
}

void testKeyedTargeted() {
    KeyedListModel m(QStringLiteral("userId"));
    QVariantList l;
    for (int i = 0; i < 500; ++i) l << user(i, QStringLiteral("k%1").arg(i, 4, 10, QChar('0')));
    m.setList(l);
    Shadow sh;
    sh.attach(m);
    int counts = 0;
    QObject::connect(&m, &KeyedListModel::countChanged, [&] { ++counts; });
    m.setList(l);   // no change
    CHECK(sh.inserts + sh.removes + sh.moves + sh.changes == 0, "an identical list must not emit signals");
    CHECK(counts == 0, "no countChanged on an identical list");
    QVariantMap u = l[250].toMap();
    u["muted"] = true;
    l[250] = u;
    m.setList(l);   // single user state
    CHECK(sh.changes == 1 && sh.inserts == 0 && sh.removes == 0 && sh.moves == 0,
          "a single change must be a single dataChanged (changed %d added %d removed %d moved %d)", sh.changes, sh.inserts, sh.removes, sh.moves);
    sh.clear();
    l.removeAt(10);
    m.setList(l);   // one left
    CHECK(sh.removes == 1 && sh.inserts == 0 && sh.changes == 0 && sh.moves == 0, "a single leave must remove a single row");
    CHECK(counts == 1, "a count change must be notified");
    sh.clear();
    l.insert(100, user(9999, QStringLiteral("yeni")));
    m.setList(l);   // one joined
    CHECK(sh.inserts == 1 && sh.removes == 0 && sh.changes == 0 && sh.moves == 0, "a single join must add a single row");
    CHECK(sh.rows == l, "shadow list");
}

void testKeyedLargeTiming() {
    KeyedListModel m(QStringLiteral("userId"));
    QVariantList l;
    for (int i = 0; i < 10000; ++i) l << user(i, QStringLiteral("k%1").arg(i));
    QElapsedTimer t;
    t.start();
    m.setList(l);
    const double first = t.nsecsElapsed() / 1e6;
    QVariantMap u = l[5000].toMap();
    u["muted"] = true;
    l[5000] = u;
    l.removeAt(123);
    t.restart();
    m.setList(l);
    const double upd = t.nsecsElapsed() / 1e6;
    std::printf("KeyedListModel 10000: first %.2f ms, single change + single removal %.2f ms\n", first, upd);
    CHECK(m.list() == l, "10000 liste");
    CHECK(upd < 200.0, "update of 10000 items too slow: %.1f ms", upd);
}

void testChatModel() {
    ChatModel m;
    QVector<ChatItem> items;
    for (int i = 0; i < 100; ++i) {
        ChatItem c;
        c.messageId = quint64(i + 1);
        c.userId = quint32(i % 3);
        c.userName = QStringLiteral("u%1").arg(i % 3);
        c.html = QStringLiteral("m%1").arg(i);
        c.timestampMs = 1700000000000LL + i * 1000;
        items << c;
    }
    m.setItems(items);
    int resets = 0, inserted = 0, changed = 0;
    QObject::connect(&m, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&m, &QAbstractItemModel::rowsInserted, [&](const QModelIndex&, int f, int l) { inserted += l - f + 1; });
    QObject::connect(&m, &QAbstractItemModel::dataChanged, [&](const QModelIndex& a, const QModelIndex& b) { changed += b.row() - a.row() + 1; });
    ChatItem c = items.last();
    c.messageId = 1000;
    m.append(c);
    CHECK(resets == 0 && inserted == 1, "append: no reset, single row (reset %d added %d)", resets, inserted);
    QVector<QStringList> readers(m.rowCount());
    readers[50] << QStringLiteral("ayse");
    m.setReaders(readers);
    CHECK(changed == 1, "setReaders changes only the affected row (%d)", changed);
    m.setReaders(readers);
    CHECK(changed == 1, "the same readers must not emit a signal again (%d)", changed);
}

// Channel unread + mention counter (A12): addUnread one row dataChanged, setUnread(0) resets the mention too
void testChannelUnread() {
    ChannelModel m;
    ChannelModel::Row a; a.id = 1; a.name = QStringLiteral("genel");
    ChannelModel::Row b; b.id = 2; b.name = QStringLiteral("oyun");
    m.reset({a, b});
    int changes = 0;
    QObject::connect(&m, &QAbstractItemModel::dataChanged, [&](const QModelIndex& tl, const QModelIndex& br, const QList<int>&) {
        CHECK(tl.row() == 1 && br.row() == 1, "only the changed row");
        ++changes;
    });
    m.addUnread(2, false);
    m.addUnread(2, true);
    CHECK(m.unread(2) == 2, "unread must be 2");
    CHECK(m.data(m.index(1), ChannelModel::MentionsRole).toInt() == 1, "mentions must be 1");
    m.setUnread(2, 0);
    CHECK(m.data(m.index(1), ChannelModel::MentionsRole).toInt() == 0, "read: mentions zero");
    CHECK(changes == 3, "update of 3 targets: %d", changes);
    CHECK(m.get(1).value(QStringLiteral("unread")).toInt() == 0, "get() unread field");
}

// Chat formatting (H3): mention full name match, trailing punctuation of links, inside code, escaping
void testChatFormat() {
    using chatfmt::format;
    auto r = format(QStringLiteral("selam @ali nasılsın"), QStringLiteral("ali"));
    CHECK(r.mentionsMe && r.html.contains(QStringLiteral(">@ali</b>")), "a full mention must be highlighted: %s", qPrintable(r.html));
    r = format(QStringLiteral("selam @alice"), QStringLiteral("ali"));
    CHECK(!r.mentionsMe && !r.html.contains(QStringLiteral("<b")), "@alice is not a mention for ali: %s", qPrintable(r.html));
    r = format(QStringLiteral("posta: veli@ali.com"), QStringLiteral("ali"));
    CHECK(!r.mentionsMe, "@ inside an e-mail is not a mention");
    r = format(QStringLiteral("@ALİ, bak"), QStringLiteral("ali"));
    CHECK(r.html.contains(QStringLiteral(", bak")), "a comma after a mention is kept");
    r = format(QStringLiteral("bak https://ornek.com/a?b=1."), QString());
    CHECK(r.html.contains(QStringLiteral("href=\"https://ornek.com/a?b=1\"")) && r.html.endsWith(QStringLiteral("</a>.")),
          "a trailing dot must not enter the link: %s", qPrintable(r.html));
    r = format(QStringLiteral("(https://ornek.com/x_(y))"), QString());
    CHECK(r.html.contains(QStringLiteral("href=\"https://ornek.com/x_(y)\"")), "dengeli parantez korunur: %s", qPrintable(r.html));
    r = format(QStringLiteral("https://ornek.com/@ali"), QStringLiteral("ali"));
    CHECK(r.html.count(QStringLiteral("<b")) == 0 && !r.mentionsMe, "@name inside a link is not highlighted: %s", qPrintable(r.html));
    r = format(QStringLiteral("`@ali https://x.com` sonra"), QStringLiteral("ali"));
    CHECK(!r.mentionsMe && !r.html.contains(QStringLiteral("<a ")), "no mention/link inside code: %s", qPrintable(r.html));
    r = format(QStringLiteral("<script>&\"x\"\nikinci"), QString());
    CHECK(r.html == QStringLiteral("&lt;script&gt;&amp;&quot;x&quot;<br>ikinci"), "escaping and newline: %s", qPrintable(r.html));
    r = format(QStringLiteral("https://a.com/\"onmouseover=x"), QString());
    CHECK(!r.html.contains(QStringLiteral("\" onmouseover")) && r.html.contains(QStringLiteral("href=\"https://a.com/\"")),
          "a quote ends the link: %s", qPrintable(r.html));
    // B1 markdown subset
    r = format(QStringLiteral("**kalın** ve *eğik* ve ~~çizik~~ ve _alt_"), QString());
    CHECK(r.html == QStringLiteral("<b>kalın</b> ve <i>eğik</i> ve <s>çizik</s> ve <i>alt</i>"), "markdown: %s", qPrintable(r.html));
    r = format(QStringLiteral("2*3*4 ve dosya_adi_x"), QString());
    CHECK(!r.html.contains(QStringLiteral("<i>")), "* and _ inside a word are not formatting: %s", qPrintable(r.html));
    r = format(QStringLiteral("`**x**` https://a.com/**b**"), QString());
    CHECK(!r.html.contains(QStringLiteral("<b>")), "no formatting in code and links: %s", qPrintable(r.html));
    r = format(QStringLiteral("> alıntı\nnormal"), QString());
    CHECK(r.html.contains(QStringLiteral("▎</span>&nbsp;alıntı<br>normal")), "quote: %s", qPrintable(r.html));
    r = format(QStringLiteral("önce\n```cpp\nint a = 1 < 2;\n**x**\n```\nsonra"), QStringLiteral("ali"));
    CHECK(r.html == QStringLiteral("önce<br><pre style=\"background:#2b2f3a\">int a = 1 &lt; 2;\n**x**</pre>sonra"),
          "code block: %s", qPrintable(r.html));
    r = format(QStringLiteral("``` yarım <b>"), QString());
    CHECK(r.html.contains(QStringLiteral("``` yarım &lt;b&gt;")), "an unmatched ``` is plain text: %s", qPrintable(r.html));
}
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    testKeyedRandom();
    testKeyedTargeted();
    testKeyedLargeTiming();
    testChatModel();
    testChatFormat();
    testChannelUnread();
    if (g_fail == 0) std::printf("ALL UI MODEL TESTS PASSED\n");
    return g_fail == 0 ? 0 : 1;
}
