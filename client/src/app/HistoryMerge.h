#pragma once
// Chat/DM history merge: the shared pure logic of onChatHistory and onDmHistory.
// Qt Core + ChatItem; knows nothing of network/model/signals.
#include <QSet>
#include <QVector>
#include <algorithm>

#include "app/Models.h"

// beforeId == 0 (newest page): the server copy wins; items in the list but not in the page are added, stable sorted by time;
//   list = merged result; the return value = full list for the model.
// beforeId != 0 (older page): list = items + list; return value = the new page to prepend to the model.
inline QVector<ChatItem> mergeHistory(QVector<ChatItem>& list, QVector<ChatItem> items, quint64 beforeId) {
    if (beforeId == 0) {
        QSet<quint64> seen;
        for (const auto& it : items) seen.insert(it.messageId);
        for (const auto& it : list)
            if (!seen.contains(it.messageId)) items.push_back(it);
        std::stable_sort(items.begin(), items.end(),
                         [](const ChatItem& a, const ChatItem& b) { return a.timestampMs < b.timestampMs; });
        list = items;
        return items;
    }
    list = items + list;
    return items;
}
