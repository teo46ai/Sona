#include "app/TrNoop.h"
#include "ActivityPackage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>

namespace actpkg {

namespace {
QString trp(const char* s) { return QCoreApplication::translate("ActivityPackage", s); }

// Windows device names and trailing dot/space: different names can end up as the same file
bool badComponent(const QString& c) {
    if (c.isEmpty() || c.startsWith('.') || c.endsWith('.') || c.endsWith(' ')) return true;
    static const QRegularExpression dev("^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\\..*)?$",
                                        QRegularExpression::CaseInsensitiveOption);
    return dev.match(c).hasMatch();
}
}  // namespace

bool validId(const QString& id) {
    if (id.isEmpty() || id.size() > 32) return false;
    for (const QChar c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

bool validVersionTag(const QString& v) {
    static const QRegularExpression re("^[A-Za-z0-9_-][A-Za-z0-9._-]{0,63}$");
    return re.match(v).hasMatch() && !v.endsWith('.') && !v.contains("..");
}

bool safeRel(const QString& rel) {
    if (rel.isEmpty() || rel.size() > 200 || rel.startsWith('/') || rel.contains("..")) return false;
    for (const QChar c : rel)
        if (c.unicode() < 0x20 || c == '\\' || c == ':') return false;
    return QDir::cleanPath(rel) == rel;
}

QMap<QString, QString> readConf(const QString& path) {
    QMap<QString, QString> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text) || f.size() > 64 * 1024) return out;
    while (!f.atEnd()) {
        QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        if (const int c = line.indexOf(" #"); c > 0) line = line.left(c).trimmed();   // trailing comment
        const int eq = line.indexOf('=');
        if (eq > 0) out.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
    return out;
}

int compareVersions(const QString& a, const QString& b) {
    const QStringList x = a.split('.'), y = b.split('.');
    for (int i = 0; i < qMax(x.size(), y.size()); ++i) {
        const int p = i < x.size() ? x[i].toInt() : 0;
        const int q = i < y.size() ? y[i].toInt() : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

QString parseInfo(const QMap<QString, QString>& conf, int hostApi, const QString& hostVersion, Info& out) {
    out = Info();
    static const QRegularExpression semver("^[0-9]{1,5}(\\.[0-9]{1,5}){0,3}([-+][A-Za-z0-9.-]{1,16})?$");

    const bool hasApi = conf.contains("api"), hasSdk = conf.contains("sdk");
    if (hasApi && hasSdk && conf.value("api") != conf.value("sdk"))
        return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'api' ve 'sdk' farklı değer veriyor"));
    if (hasApi || hasSdk) {
        bool ok = false;
        out.api = conf.value(hasApi ? "api" : "sdk").toInt(&ok);
        if (!ok || out.api < 1) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'api' pozitif bir tamsayı olmalı"));
    }
    if (out.api > hostApi)
        return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Bu etkinlik Sona'nın daha yeni bir sürümünü istiyor (API %1, bu sürüm %2). Uygulamayı güncelleyin."))
            .arg(out.api).arg(hostApi);

    out.version = conf.value("version");
    if (!out.version.isEmpty() && (out.version.size() > 32 || !semver.match(out.version).hasMatch()))
        return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'version' sürüm numarası olmalı (ör. 1.2.0)"));
    out.author = conf.value("author");
    if (out.author.size() > 64) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'author' en fazla 64 karakter"));

    out.minHost = conf.value("min_host");
    if (!out.minHost.isEmpty()) {
        if (!semver.match(out.minHost).hasMatch()) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'min_host' sürüm numarası olmalı (ör. 2.13.0)"));
        if (compareVersions(out.minHost, hostVersion) > 0)
            return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Bu etkinlik en az Sona %1 istiyor (bu sürüm %2).")).arg(out.minHost, hostVersion);
    }

    if (conf.contains("capabilities")) {
        out.declaredCapabilities = true;
        out.capabilities = 0;
        const QStringList list = conf.value("capabilities").split(',', Qt::SkipEmptyParts);
        for (const QString& raw : list) {
            const QString c = raw.trimmed();
            if (c.isEmpty() || c == "none") continue;
            if (c == "state") out.capabilities |= CapState;
            else if (c == "events") out.capabilities |= CapEvents;
            else if (c == "files") out.capabilities |= CapFiles;
            else if (c == "storage") out.capabilities |= CapStorage;
            else if (c == "notify") out.capabilities |= CapNotify;
            else return trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: bilinmeyen yetenek '%1'")).arg(c.left(32));
        }
    }
    if (conf.contains("requires")) out.warnings << trp(QT_TRANSLATE_NOOP("ActivityPackage", "activity.conf: 'requires' henüz desteklenmiyor, yok sayıldı"));
    return {};
}

QString checkFiles(const QVector<File>& files, const QString& entry) {
    if (files.size() > kMaxFiles) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketinde çok fazla dosya var"));
    qint64 total = 0;
    bool hasEntry = false;
    QSet<QString> seen;
    for (const File& f : files) {
        if (!safeRel(f.path)) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketinde geçersiz dosya yolu"));
        for (const QString& c : f.path.split('/'))
            if (badComponent(c)) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketinde geçersiz dosya adı"));
        const QString key = f.path.toLower();
        if (seen.contains(key)) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketinde yinelenen dosya yolu"));
        seen.insert(key);
        if (f.size < 0 || f.size > kMaxFileSize) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketinde çok büyük dosya var"));
        total += f.size;
        hasEntry |= f.path == entry;
    }
    if (total > kMaxTotalSize) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik paketi çok büyük"));
    if (!hasEntry) return trp(QT_TRANSLATE_NOOP("ActivityPackage", "Etkinlik giriş dosyası yok"));
    return {};
}

}  // namespace actpkg
