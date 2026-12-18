#pragma once
// QML list models: rooms (+ the users in them), chat messages, watched streams

#include <QAbstractListModel>
#include <QDateTime>
#include <QVariantList>
#include <QVector>

// ----------------------------------------------------------------- odalar
class ChannelModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
public:
    enum Roles { IdRole = Qt::UserRole + 1, NameRole, UsersRole, UserCountRole, UnreadRole, ColorRole, IconRole, MentionsRole };
    struct Row {
        quint32 id = 0;
        QString name;
        QVariantList users;
        int unread = 0;
        int mentions = 0;   // unread ones that mention me (client side)
        QString color;   // "" = default, "#rrggbb"
        QString icon;    // "", "preset:<anahtar>", "emoji:<emoji>"
    };

    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& = {}) const override { return int(rows_.size()); }
    QVariant data(const QModelIndex& idx, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void reset(const QVector<Row>& rows);
    void add(const Row& r);
    void remove(quint32 id);
    void setUsers(quint32 id, const QVariantList& users);
    void setUnread(quint32 id, int n);
    // New unread message: counter +1, mention counter +1 too if mentioned (one dataChanged)
    void addUnread(quint32 id, bool mention);
    void setMeta(quint32 id, const QString& name, const QString& color, const QString& icon);
    int unread(quint32 id) const;
    bool contains(quint32 id) const { return indexOf(id) >= 0; }
    int rowOf(quint32 id) const { return indexOf(id); }
    QString nameOf(quint32 id) const;
    quint32 firstId() const { return rows_.isEmpty() ? 0 : rows_.first().id; }
    Q_INVOKABLE QVariantMap get(int row) const;

signals:
    void countChanged();

private:
    int indexOf(quint32 id) const;
    QVector<Row> rows_;
};

// ----------------------------------------------------------------- sohbet
struct ChatItem {
    quint64 messageId = 0;
    quint32 userId = 0;
    QString userName;
    QString html;     // escaped + links (rich message: only the html of the ordinary text, for link previews)
    QString raw;      // the message text exactly as sent (Copy message, code blocks); never changed by formatting
    bool rich = false; // long message or ```code``` block: shown by segments (chatfmt::formatRich), not by html
    qint64 timestampMs = 0;
    bool mentionsMe = false;
    bool emojiOnly = false;   // emoji only -> show large
    quint64 fileId = 0;
    QString fileName;
    quint64 fileSize = 0;
    bool fileAvailable = false;
    bool deleted = false;     // the sender deleted it
    QStringList readers;      // those whose read position is at this message (shown under it with avatars)
};

class ChatModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
public:
    enum Roles {
        MessageIdRole = Qt::UserRole + 1, UserIdRole, UserNameRole, HtmlRole, TimeRole, DateRole,
        CompactRole, ShowDateRole, SelfRole, MentionRole, TimestampRole,
        EmojiOnlyRole, FileIdRole, FileNameRole, FileSizeRole, FileAvailableRole, IsImageRole, HasTextRole,
        DeletedRole, ReadersRole, RawRole, RichRole
    };
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex& = {}) const override { return int(items_.size()); }
    QVariant data(const QModelIndex& idx, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setSelfId(quint32 id) { selfId_ = id; }
    void setItems(const QVector<ChatItem>& items);
    void append(const ChatItem& item);
    void prepend(const QVector<ChatItem>& older);
    void markFileRemoved(quint64 fileId);
    void markDeleted(quint64 messageId);
    void clear();
    quint64 oldestId() const { return items_.isEmpty() ? 0 : items_.first().messageId; }
    quint64 newestId() const { return items_.isEmpty() ? 0 : items_.last().messageId; }
    // Scroll anchor: row of the message id (-1: none). Ids are ascending → binary search; linear if the order is broken.
    Q_INVOKABLE int rowOfMessage(double messageId) const;
    const QVector<ChatItem>& items() const { return items_; }
    // reader list per row (size = row count); only changed rows are updated
    void setReaders(const QVector<QStringList>& perRow);
    // So "Today/Yesterday" labels refresh when the day changes (DateRole only)
    void refreshDates();

signals:
    void countChanged();

private:
    QVector<ChatItem> items_;
    quint32 selfId_ = 0;
};

// ----------------------------------------------------------------- streams
class StreamModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
public:
    enum Roles { UserIdRole = Qt::UserRole + 1, UserNameRole, WidthRole, HeightRole, FpsRole, HasAudioRole,
                 KbpsRole, DegradedRole };
    struct Row {
        quint32 userId = 0;
        QString userName;
        int width = 0, height = 0, fps = 0;
        bool hasAudio = false;
        int kbps = 0;
        bool degraded = false;
    };
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex& = {}) const override { return int(rows_.size()); }
    QVariant data(const QModelIndex& idx, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void add(const Row& r);
    void remove(quint32 userId);
    void update(const Row& r);
    void setQuality(quint32 userId, int kbps, int fps, bool degraded);
    bool contains(quint32 userId) const;
    void clear();
    QVector<quint32> ids() const;

signals:
    void countChanged();

private:
    QVector<Row> rows_;
};

// ------------------------------------------------- keyed QVariantMap list (targeted update)
// Giving a JS array to a QML Repeater recreates all delegates on every change. This model compares the new list
// with the previous one by the key field and emits only row insert/remove/move/change signals.
// There is a single role ("modelData"), so QML delegates use `modelData` unchanged.
class KeyedListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
public:
    explicit KeyedListModel(QString keyField, QObject* parent = nullptr)
        : QAbstractListModel(parent), keyField_(std::move(keyField)) {}
    int rowCount(const QModelIndex& = {}) const override { return int(rows_.size()); }
    QVariant data(const QModelIndex& idx, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole + 1, "modelData"}}; }
    void setList(const QVariantList& list);
    const QVariantList& list() const { return rows_; }

signals:
    void countChanged();

private:
    QVariant keyOf(const QVariant& v) const { return v.toMap().value(keyField_); }
    QString keyField_;
    QVariantList rows_;
};
