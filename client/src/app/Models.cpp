#include "Models.h"
#include <algorithm>

#include <QCoreApplication>
#include <QLocale>
#include <QSet>

// =============================================================== ChannelModel
QVariant ChannelModel::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() >= rows_.size()) return {};
    const Row& r = rows_[idx.row()];
    switch (role) {
    case IdRole: return r.id;
    case NameRole: return r.name;
    case UsersRole: return r.users;
    case UserCountRole: return int(r.users.size());
    case UnreadRole: return r.unread;
    case MentionsRole: return r.mentions;
    case ColorRole: return r.color;
    case IconRole: return r.icon;
    default: return {};
    }
}

QHash<int, QByteArray> ChannelModel::roleNames() const {
    return {{IdRole, "channelId"}, {NameRole, "name"}, {UsersRole, "users"}, {UserCountRole, "userCount"},
            {UnreadRole, "unread"}, {ColorRole, "nameColor"}, {IconRole, "icon"}, {MentionsRole, "mentions"}};
}

void ChannelModel::reset(const QVector<Row>& rows) {
    beginResetModel();
    rows_ = rows;
    endResetModel();
    emit countChanged();
}

void ChannelModel::add(const Row& r) {
    if (contains(r.id)) return;
    beginInsertRows({}, int(rows_.size()), int(rows_.size()));
    rows_.push_back(r);
    endInsertRows();
    emit countChanged();
}

void ChannelModel::remove(quint32 id) {
    const int i = indexOf(id);
    if (i < 0) return;
    beginRemoveRows({}, i, i);
    rows_.removeAt(i);
    endRemoveRows();
    emit countChanged();
}

void ChannelModel::setUsers(quint32 id, const QVariantList& users) {
    const int i = indexOf(id);
    if (i < 0 || rows_[i].users == users) return;
    rows_[i].users = users;
    emit dataChanged(index(i), index(i), {UsersRole, UserCountRole});
}

void ChannelModel::setUnread(quint32 id, int n) {
    const int i = indexOf(id);
    if (i < 0 || (rows_[i].unread == n && (n != 0 || rows_[i].mentions == 0))) return;
    rows_[i].unread = n;
    if (n == 0) rows_[i].mentions = 0;
    emit dataChanged(index(i), index(i), {UnreadRole, MentionsRole});
}

void ChannelModel::addUnread(quint32 id, bool mention) {
    const int i = indexOf(id);
    if (i < 0) return;
    ++rows_[i].unread;
    if (mention) ++rows_[i].mentions;
    emit dataChanged(index(i), index(i), mention ? QList<int>{UnreadRole, MentionsRole} : QList<int>{UnreadRole});
}

void ChannelModel::setMeta(quint32 id, const QString& name, const QString& color, const QString& icon) {
    const int i = indexOf(id);
    if (i < 0) return;
    Row& r = rows_[i];
    if (r.name == name && r.color == color && r.icon == icon) return;
    r.name = name;
    r.color = color;
    r.icon = icon;
    emit dataChanged(index(i), index(i), {NameRole, ColorRole, IconRole});
}

int ChannelModel::unread(quint32 id) const {
    const int i = indexOf(id);
    return i < 0 ? 0 : rows_[i].unread;
}

QString ChannelModel::nameOf(quint32 id) const {
    const int i = indexOf(id);
    return i < 0 ? QString() : rows_[i].name;
}

QVariantMap ChannelModel::get(int row) const {
    if (row < 0 || row >= rows_.size()) return {};
    return {{"channelId", rows_[row].id}, {"name", rows_[row].name}, {"nameColor", rows_[row].color}, {"icon", rows_[row].icon},
            {"unread", rows_[row].unread}};
}

int ChannelModel::indexOf(quint32 id) const {
    for (int i = 0; i < rows_.size(); ++i)
        if (rows_[i].id == id) return i;
    return -1;
}

// ================================================================== ChatModel
namespace {
bool sameDay(qint64 a, qint64 b) {
    return QDateTime::fromMSecsSinceEpoch(a).date() == QDateTime::fromMSecsSinceEpoch(b).date();
}
}

QVariant ChatModel::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() >= items_.size()) return {};
    const int row = idx.row();
    const ChatItem& m = items_[row];
    const ChatItem* prev = row > 0 ? &items_[row - 1] : nullptr;
    switch (role) {
    case MessageIdRole: return m.messageId;
    case UserIdRole: return m.userId;
    case UserNameRole: return m.userName;
    case HtmlRole: return m.html;
    case TimestampRole: return m.timestampMs;
    case TimeRole: return QDateTime::fromMSecsSinceEpoch(m.timestampMs).toString(QStringLiteral("HH:mm"));
    case DateRole: {
        const QDate d = QDateTime::fromMSecsSinceEpoch(m.timestampMs).date();
        const QDate today = QDate::currentDate();
        if (d == today) return QCoreApplication::translate("ChatModel", "Bugün");
        if (d == today.addDays(-1)) return QCoreApplication::translate("ChatModel", "Dün");
        return QLocale().toString(d, QStringLiteral("d MMMM yyyy"));
    }
    case ShowDateRole: return !prev || !sameDay(prev->timestampMs, m.timestampMs);
    case CompactRole:
        // Consecutive messages from one person within 5 min are grouped
        return prev && !prev->deleted && !m.deleted && prev->userId == m.userId && prev->userName == m.userName &&
               m.timestampMs - prev->timestampMs < 5 * 60 * 1000 && sameDay(prev->timestampMs, m.timestampMs);
    case SelfRole: return m.userId == selfId_;
    case MentionRole: return m.mentionsMe;
    case EmojiOnlyRole: return m.emojiOnly;
    case FileIdRole: return double(m.fileId);
    case FileNameRole: return m.fileName;
    case FileSizeRole: return double(m.fileSize);
    case FileAvailableRole: return m.fileAvailable;
    case IsImageRole: {
        const QString ext = m.fileName.section('.', -1).toLower();
        return m.fileId && (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "webp" || ext == "bmp");
    }
    case HasTextRole: return !m.html.isEmpty() || !m.raw.isEmpty();
    case RawRole: return m.raw;
    case RichRole: return m.rich;
    case DeletedRole: return m.deleted;
    case ReadersRole: return m.readers;
    default: return {};
    }
}

QHash<int, QByteArray> ChatModel::roleNames() const {
    return {{MessageIdRole, "messageId"}, {UserIdRole, "userId"},   {UserNameRole, "userName"},
            {HtmlRole, "html"},           {TimeRole, "timeText"},   {DateRole, "dateText"},
            {CompactRole, "compact"},     {ShowDateRole, "showDate"}, {SelfRole, "isSelf"},
            {MentionRole, "mentionsMe"},  {TimestampRole, "timestamp"}, {EmojiOnlyRole, "emojiOnly"},
            {FileIdRole, "fileId"},       {FileNameRole, "fileName"}, {FileSizeRole, "fileSize"},
            {FileAvailableRole, "fileAvailable"}, {IsImageRole, "isImage"}, {HasTextRole, "hasText"},
            {DeletedRole, "deleted"}, {ReadersRole, "readers"}, {RawRole, "raw"}, {RichRole, "rich"}};
}

void ChatModel::setItems(const QVector<ChatItem>& items) {
    beginResetModel();
    items_ = items;
    endResetModel();
    emit countChanged();
}

void ChatModel::append(const ChatItem& item) {
    beginInsertRows({}, int(items_.size()), int(items_.size()));
    items_.push_back(item);
    endInsertRows();
    emit countChanged();
}

void ChatModel::prepend(const QVector<ChatItem>& older) {
    if (older.isEmpty()) return;
    beginInsertRows({}, 0, int(older.size()) - 1);
    items_ = older + items_;
    endInsertRows();
    // the grouping/date information of the old first line may have changed
    const int boundary = int(older.size());
    if (boundary < items_.size()) emit dataChanged(index(boundary), index(boundary));
    emit countChanged();
}

void ChatModel::markFileRemoved(quint64 fileId) {
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i].fileId == fileId && items_[i].fileAvailable) {
            items_[i].fileAvailable = false;
            emit dataChanged(index(i), index(i), {FileAvailableRole});
        }
    }
}

void ChatModel::markDeleted(quint64 messageId) {
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i].messageId != messageId) continue;
        ChatItem& m = items_[i];
        m.deleted = true;
        m.html.clear();
        m.emojiOnly = false;
        m.fileId = 0;
        m.fileName.clear();
        m.fileSize = 0;
        m.fileAvailable = false;
        // the grouping of this line and the next changes
        emit dataChanged(index(i), index(std::min(i + 1, int(items_.size()) - 1)));
        break;
    }
}

void ChatModel::clear() { setItems({}); }

int ChatModel::rowOfMessage(double messageId) const {
    const quint64 id = quint64(messageId);
    if (id == 0 || items_.isEmpty()) return -1;
    auto it = std::lower_bound(items_.cbegin(), items_.cend(), id, [](const ChatItem& c, quint64 v) { return c.messageId < v; });
    if (it != items_.cend() && it->messageId == id) return int(it - items_.cbegin());
    for (int i = 0; i < items_.size(); ++i) if (items_[i].messageId == id) return i;   // out of order (local/temporary id)
    return -1;
}

// ================================================================ StreamModel
QVariant StreamModel::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() >= rows_.size()) return {};
    const Row& r = rows_[idx.row()];
    switch (role) {
    case UserIdRole: return r.userId;
    case UserNameRole: return r.userName;
    case WidthRole: return r.width;
    case HeightRole: return r.height;
    case FpsRole: return r.fps;
    case HasAudioRole: return r.hasAudio;
    case KbpsRole: return r.kbps;
    case DegradedRole: return r.degraded;
    default: return {};
    }
}

QHash<int, QByteArray> StreamModel::roleNames() const {
    return {{UserIdRole, "userId"}, {UserNameRole, "userName"}, {WidthRole, "streamWidth"},
            {HeightRole, "streamHeight"}, {FpsRole, "streamFps"}, {HasAudioRole, "hasAudio"},
            {KbpsRole, "streamKbps"}, {DegradedRole, "degraded"}};
}

void StreamModel::add(const Row& r) {
    if (contains(r.userId)) return;
    beginInsertRows({}, int(rows_.size()), int(rows_.size()));
    rows_.push_back(r);
    endInsertRows();
    emit countChanged();
}

void StreamModel::remove(quint32 userId) {
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_[i].userId == userId) {
            beginRemoveRows({}, i, i);
            rows_.removeAt(i);
            endRemoveRows();
            emit countChanged();
            return;
        }
    }
}

void StreamModel::update(const Row& r) {
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_[i].userId == r.userId) {
            rows_[i] = r;
            emit dataChanged(index(i), index(i));
            return;
        }
    }
}

void StreamModel::setQuality(quint32 userId, int kbps, int fps, bool degraded) {
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_[i].userId == userId) {
            rows_[i].kbps = kbps;
            if (fps > 0) rows_[i].fps = fps;
            rows_[i].degraded = degraded;
            emit dataChanged(index(i), index(i), {KbpsRole, FpsRole, DegradedRole});
            return;
        }
    }
}

bool StreamModel::contains(quint32 userId) const {
    for (const auto& r : rows_)
        if (r.userId == userId) return true;
    return false;
}

void StreamModel::clear() {
    beginResetModel();
    rows_.clear();
    endResetModel();
    emit countChanged();
}

QVector<quint32> StreamModel::ids() const {
    QVector<quint32> out;
    for (const auto& r : rows_) out.push_back(r.userId);
    return out;
}

void ChatModel::setReaders(const QVector<QStringList>& perRow) {
    if (perRow.size() != items_.size()) return;
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i].readers == perRow[i]) continue;
        items_[i].readers = perRow[i];
        emit dataChanged(index(i), index(i), {ReadersRole});
    }
}

// ============================================================== KeyedListModel
QVariant KeyedListModel::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() >= rows_.size() || role != Qt::UserRole + 1) return {};
    return rows_[idx.row()];
}

void KeyedListModel::setList(const QVariantList& list) {
    const int before = int(rows_.size());
    // 1) remove keys not in the new list, from the end
    QSet<QString> keep;
    keep.reserve(list.size());
    for (const QVariant& v : list) keep.insert(keyOf(v).toString());
    for (int i = int(rows_.size()) - 1; i >= 0; --i) {
        if (keep.contains(keyOf(rows_[i]).toString())) continue;
        beginRemoveRows({}, i, i);
        rows_.removeAt(i);
        endRemoveRows();
    }
    // 2) place in order: same key in place -> compare content, elsewhere -> move, missing -> insert
    for (int i = 0; i < list.size(); ++i) {
        const QVariant key = keyOf(list[i]);
        if (i < rows_.size() && keyOf(rows_[i]) == key) {
            if (rows_[i] != list[i]) {
                rows_[i] = list[i];
                emit dataChanged(index(i), index(i));
            }
            continue;
        }
        int from = -1;
        for (int j = i + 1; j < rows_.size(); ++j)
            if (keyOf(rows_[j]) == key) { from = j; break; }
        if (from >= 0) {
            beginMoveRows({}, from, from, {}, i);
            rows_.move(from, i);
            endMoveRows();
            if (rows_[i] != list[i]) {
                rows_[i] = list[i];
                emit dataChanged(index(i), index(i));
            }
        } else {
            beginInsertRows({}, i, i);
            rows_.insert(i, list[i]);
            endInsertRows();
        }
    }
    if (int(rows_.size()) != before) emit countChanged();
}

void ChatModel::refreshDates() {
    if (items_.isEmpty()) return;
    emit dataChanged(index(0), index(int(items_.size()) - 1), {DateRole});
}
