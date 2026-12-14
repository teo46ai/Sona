// mergeHistory (E3-lite): the merge contract of chat and DM history (behaviour of the old inline code).
#include <cstdio>

#include "app/HistoryMerge.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static ChatItem mk(quint64 id, qint64 ts, const char* html = "") {
    ChatItem c;
    c.messageId = id;
    c.timestampMs = ts;
    c.html = html;
    return c;
}
static QVector<quint64> ids(const QVector<ChatItem>& v) {
    QVector<quint64> o;
    for (const auto& c : v) o.push_back(c.messageId);
    return o;
}

int main() {
    {   // empty list + first page
        QVector<ChatItem> list;
        auto shown = mergeHistory(list, {mk(1, 10), mk(2, 20)}, 0);
        CHECK(ids(shown) == QVector<quint64>({1, 2}) && ids(list) == ids(shown));
    }
    {   // first page: the server copy wins, ones only in the list are kept, stable sort by time
        QVector<ChatItem> list = {mk(2, 20, "eski"), mk(5, 50, "canli")};
        auto shown = mergeHistory(list, {mk(1, 10), mk(2, 20, "sunucu"), mk(3, 30)}, 0);
        CHECK(ids(shown) == QVector<quint64>({1, 2, 3, 5}));
        CHECK(shown[1].html == "sunucu");
        CHECK(ids(list) == ids(shown));
    }
    {   // equal timestamp: the order in the server page is kept (stable), those in the list last
        QVector<ChatItem> list = {mk(9, 10)};
        auto shown = mergeHistory(list, {mk(1, 10), mk(2, 10)}, 0);
        CHECK(ids(shown) == QVector<quint64>({1, 2, 9}));
    }
    {   // old page: prepended; only the new page goes to the model
        QVector<ChatItem> list = {mk(5, 50), mk(6, 60)};
        auto shown = mergeHistory(list, {mk(3, 30), mk(4, 40)}, 5);
        CHECK(ids(shown) == QVector<quint64>({3, 4}));
        CHECK(ids(list) == QVector<quint64>({3, 4, 5, 6}));
    }
    {   // old page: NO dedup (original behaviour)
        QVector<ChatItem> list = {mk(5, 50)};
        mergeHistory(list, {mk(5, 50)}, 5);
        CHECK(ids(list) == QVector<quint64>({5, 5}));
    }
    if (g_fail) { std::printf("%d CHECKS FAILED\n", g_fail); return 1; }
    std::printf("ALL HISTORY MERGE TESTS PASSED\n");
    return 0;
}
