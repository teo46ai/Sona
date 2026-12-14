#include "ConnectionFile.h"

#include <QFile>
#include <QHash>
#include <QHostAddress>
#include <QStringDecoder>

namespace connfile {
namespace {

// A flat JSON object with string and non-negative integer values. Anything else is rejected, and so are
// repeated keys (QJsonDocument would silently keep the last one).
class Reader {
public:
    explicit Reader(const QString& s) : s_(s) {}

    bool object(QHash<QString, QString>& strings, QHash<QString, qint64>& numbers) {
        if (!take(u'{')) return false;
        do {
            QString key, value;
            if (!string(key) || strings.contains(key) || numbers.contains(key) || !take(u':')) return false;
            space();
            if (at(u'"')) {
                if (!string(value)) return false;
                strings.insert(key, value);
            } else {
                qint64 n = 0;
                int digits = 0;
                while (i_ < s_.size() && s_[i_] >= u'0' && s_[i_] <= u'9' && digits < 10) {
                    n = n * 10 + (s_[i_].unicode() - u'0');
                    ++i_;
                    ++digits;
                }
                if (digits == 0 || digits >= 10) return false;
                numbers.insert(key, n);
            }
        } while (take(u','));
        if (!take(u'}')) return false;
        space();
        return i_ == s_.size();
    }

private:
    void space() {
        while (i_ < s_.size() && (s_[i_] == u' ' || s_[i_] == u'\t' || s_[i_] == u'\r' || s_[i_] == u'\n')) ++i_;
    }
    bool at(char16_t c) const { return i_ < s_.size() && s_[i_] == QChar(c); }
    bool take(char16_t c) {
        space();
        if (!at(c)) return false;
        ++i_;
        return true;
    }
    bool string(QString& out) {
        if (!take(u'"')) return false;
        while (i_ < s_.size()) {
            QChar c = s_[i_++];
            if (c == u'"') return true;
            if (c == u'\\') {   // only the escapes a descriptor can need
                if (i_ >= s_.size()) return false;
                c = s_[i_++];
                if (c != u'"' && c != u'\\' && c != u'/') return false;
            }
            // control, format (bidirectional overrides) and line separator characters
            const QChar::Category k = c.category();
            if (k == QChar::Other_Control || k == QChar::Other_Format || k == QChar::Separator_Line || k == QChar::Separator_Paragraph)
                return false;
            out += c;
        }
        return false;
    }
    const QString& s_;
    qsizetype i_ = 0;
};

}  // namespace

bool validHost(const QString& host) {
    if (host.isEmpty() || host.size() > 253) return false;
    for (const QChar c : host)
        if (c.unicode() > 0x7e || c.unicode() <= 0x20 || c == u'%') return false;
    QHostAddress a;
    if (host.contains(u':')) return a.setAddress(host) && a.protocol() == QAbstractSocket::IPv6Protocol;
    bool anyLetter = false;
    const QStringList labels = host.split(u'.');
    for (const QString& label : labels) {
        if (label.isEmpty() || label.size() > 63 || label.startsWith(u'-') || label.endsWith(u'-')) return false;
        for (const QChar c : label) {
            const bool letter = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
            if (!letter && !(c >= u'0' && c <= u'9') && c != u'-') return false;
            anyLetter |= letter;
        }
    }
    if (anyLetter) return true;
    return labels.size() == 4 && a.setAddress(host) && a.protocol() == QAbstractSocket::IPv4Protocol;
}

Error parse(const QByteArray& data, Info& out) {
    if (data.isEmpty() || data.size() > kMaxBytes) return Error::Invalid;
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = utf8.decode(data);
    if (utf8.hasError()) return Error::Invalid;
    QHash<QString, QString> str;
    QHash<QString, qint64> num;
    if (!Reader(text).object(str, num)) return Error::Invalid;
    if (str.value("format") != u"sona-connection" || !num.contains("version")) return Error::Invalid;
    if (num.value("version") != 1) return Error::Version;

    const QString trust = str.value("trust");
    const bool pinned = trust == u"pin";
    if (!pinned && trust != u"ca") return Error::Invalid;
    // exactly the fields of version 1
    if (str.size() != (pinned ? 5 : 4) || num.size() != 2 || !str.contains("name") || !str.contains("host") || !num.contains("port"))
        return Error::Invalid;

    Info r;
    r.name = str.value("name").trimmed();
    r.host = str.value("host");
    const qint64 port = num.value("port");
    if (r.name.size() > 64 || !validHost(r.host) || port < 1 || port > 65535) return Error::Invalid;
    r.port = int(port);
    if (pinned) {
        const QString fp = str.value("fingerprint");
        if (fp.size() != 64) return Error::Invalid;
        for (const QChar c : fp)
            if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f') || (c >= u'A' && c <= u'F'))) return Error::Invalid;
        r.fingerprint = fp.toLower().toLatin1();
    }
    out = r;
    return Error::None;
}

Error load(const QString& path, Info& out) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return Error::Unreadable;
    return parse(f.read(kMaxBytes + 1), out);
}

QString addressText(const Info& info) {
    const bool v6 = info.host.contains(u':');
    if (info.port == 7777) return v6 ? u'[' + info.host + u']' : info.host;
    return (v6 ? u'[' + info.host + u']' : info.host) + u':' + QString::number(info.port);
}

}  // namespace connfile
