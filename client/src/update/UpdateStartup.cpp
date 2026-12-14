#include "UpdateStartup.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>

namespace updatestartup {

static QString stagingDir() { return QCoreApplication::applicationDirPath() + "/.sona-update"; }

Args parse(const QStringList& arguments) {
    static const QRegularExpression hex32("^[0-9a-f]{32}$");
    Args a;
    for (const QString& s : arguments) {
        if (s.startsWith("--update-health=") && hex32.match(s.mid(16)).hasMatch()) a.healthToken = s.mid(16);
        else if (s.startsWith("--update-rolledback=")) a.rolledBackSequence = s.mid(20).toULongLong();
    }
    return a;
}

bool recoverIfNeeded(const Args& args) {
    if (!args.healthToken.isEmpty()) return false;   // the updater is probing us
    const QString dir = stagingDir();
    if (!QDir(dir).exists()) return false;
    QFile journal(dir + "/journal.json");
    QString state;
    if (journal.open(QIODevice::ReadOnly) && journal.size() < 2 * 1024 * 1024)
        state = QJsonDocument::fromJson(journal.readAll()).object().value("state").toString();
#ifdef _WIN32
    const bool unfinished = state == "PREPARED" || state == "BACKUP" || state == "INSTALL" ||
                            state == "AWAIT_HEALTH" || state == "ROLLING_BACK";
    const QString updater = dir + "/run/SonaUpdater.exe";
    if (unfinished && args.rolledBackSequence == 0 && QFile::exists(updater)) {
        QStringList a{"--recover", "--relaunch", "--staging", QDir::toNativeSeparators(dir)};
#ifdef TELSIZ_UPDATE_TEST_KEYS
        a += qEnvironmentVariable("SONA_UPDATE_TEST_UPDATER_ARGS").split(' ', Qt::SkipEmptyParts);
#endif
        if (QProcess::startDetached(updater, a, dir + "/run")) return true;
    }
    if (unfinished || state == "FAILED") return false;   // evidence is kept
#endif
    QDir(dir + "/run").removeRecursively();   // cannot be deleted while the updater still runs: on the next start
    QFile::remove(dir + "/package.zip.part");
    return false;
}

void writeHealth(const QString& token) {
    if (token.isEmpty()) return;
    QFile f(stagingDir() + "/health-" + token + ".ok");
    if (!f.exists() && f.open(QIODevice::WriteOnly)) f.write("ok\n");
}

}  // namespace updatestartup
