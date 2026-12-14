#include "Settings.h"

#include "SecureStore.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {
const QHash<QString, QVariant>& defaults() {
    static const QHash<QString, QVariant> d = {
        // update (trust root and source are NOT here: compiled in)
        {"update/enabled", true},
        {"update/autoDownload", false},
        {"update/channel", "stable"},
        // ses
        {"audio/inputDevice", QString()},
        {"audio/outputDevice", QString()},
        {"audio/inputGain", 140},          // %  (2.4: the default 40% was raised)
        {"audio/outputVolume", 140},       // %  (the soft limiter prevents clipping)
        {"audio/noiseSuppression", true},
        {"audio/noiseStrength", 100},      // %
        {"audio/voiceMode", 0},            // 0 voice activity, 1 push to talk, 2 continuous
        {"audio/vadThreshold", -50},       // dB
        {"audio/bitrate", 64},             // kbps
        {"audio/fec", true},
        {"audio/musicMode", false},
        {"audio/pttKey", 0},               // Qt::Key
        {"audio/pttKeyName", QString()},
        {"ui/fontFamily", ""},             // "" Sona default, "system" or a family name (on restart)
        {"ui/chatFont", ""},               // "" same as interface | system | noto | mono
        {"ui/fontScale", 100},             // interface font size percent (90-120)
        {"ui/chatFontSize", 14},           // chat font size (12-20)
        {"ui/collapsed/dms", false},      // are the sidebar sections collapsed
        {"ui/collapsed/online", false},
        {"audio/pttReleaseMs", 200},
        {"audio/cues", true},
        {"audio/echoCancel", true},
        {"audio/lowLatency", false},
        {"audio/highPass", true},          // desk vibration / hum filter
        {"audio/transientSuppression", 1}, // keyboard/click suppression: 0 off, 1 medium, 2 strong
        {"audio/distanceGate", false},     // uzak ses filtresi
        {"audio/distanceGateDb", -45},     // dB
        // stream
        {"stream/resolution", 1080},       // 720, 1080, 1440, 0 = yerel
        {"stream/fps", 60},
        {"stream/bitrate", 8000},          // kbps
        {"stream/encoder", QStringLiteral("auto")},
        {"stream/cursor", true},
        {"stream/gpuEncode", false},       // experimental: D3D11 texture to NVENC (no CPU read)
        {"stream/audio", true},
        {"ui/linkPreviews", true},         // link preview cards in chat (platform allowlist); your IP is visible to the linked site
        {"ui/linkPreviewsGeneric", false}, // general Open Graph preview for sites outside the allowlist (default OFF)
        {"activities/developer", false},   // activity developer: "test from folder" (off by default)
        {"stream/qualityMode", 0},         // 0 Quality First (default), 1 Constant Quality, 2 Balanced (old algorithm)
        {"perf/healingMode", 1},           // Self-Healing Engine: 0 off, 1 shadow (detection/decision log only), 2 active-experimental
        {"perf/adaptiveMode", 1},          // Adaptive Engine: 0 off, 1 shadow (decision log only), 2 active-experimental
        {"perf/resourceMode", 1},          // Resource management: 0 off, 1 shadow (decision log only), 2 active
        // interface
        {"ui/lastChannel", 0},
        {"ui/chatWidth", 360},
        {"ui/sidebarWidth", 272},
        {"ui/streamLayout", 0},            // 0 grid, 1 focus
        {"ui/closeToTray", true},
        {"ui/trayHintShown", false},
        {"ui/notifications", true},
        {"ui/graphicsApi", "auto"},
        {"ui/startMenuShortcut", true},
        {"files/askLocation", true},     // kaydederken konum sor
        {"ui/dnd", false},               // do not disturb: notification and message sounds off
        {"ui/autostart", false},         // start with Windows
        {"ui/startHidden", true},        // wait in the system tray when started automatically
        {"ui/language", "system"},        // system | tr | en (old installs get "tr" on first start)
        {"ui/theme", "dark"},            // dark, midnight, amoled, graphite, light
        {"ui/accent", "violet"},
        {"ui/density", 0},               // 0 rahat, 1 kompakt
        {"activities/approved", QStringList()},   // activity packages allowed to run (server|id|digest)
        {"sound/theme", 0},
        {"sound/volume", 70},
        {"sound/clipMessage", QString()},   // "" = default (sounds/Message.wav)
        {"sound/clipStream", QString()},    // "" = default (sounds/Stream.wav)
        {"sound/clipJoin", QString()},      // "" = default (sounds/User joined.wav)
        {"sound/messages", true},
        {"sound/mentions", true},
    };
    return d;
}
}

Settings::Settings(QObject* parent) : QObject(parent), s_(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz") {}

QVariant Settings::value(const QString& key) const {
    const QVariant def = defaults().value(key);
    const QVariant v = s_.value(key, def);
    // INI files read everything back as text ("2", "true"): convert to the default's type for === comparisons in QML
    if (def.isValid() && !def.isNull() && v.metaType() != def.metaType()) {
        QVariant c = v;
        if (c.convert(def.metaType())) return c;
    }
    return v;
}

void Settings::setValue(const QString& key, const QVariant& v) {
    if (value(key) == v) return;
    s_.setValue(key, v);
    emit valueChanged(key);
    // The application's internal records (transfer queue, file maps, recent items...) are not interface settings:
    // do not raise the revision for them, or every write recomputes all appSettings.get(...) bindings.
    static const char* internalPrefixes[] = {"activities/", "transfers/", "files/registry", "files/local", "files/saveDir",
                                             "profile/recent", "ui/recentEmojis", "servers/",
                                             "volumes/", "streamVolume/"};   // per person volume: read by AppController, no QML binding
    for (const char* p : internalPrefixes)
        if (key.startsWith(QLatin1String(p))) return;
    ++revision_;
    emit revisionChanged();
}

void Settings::resetToDefaults(const QStringList& prefixes, const QStringList& except) {
    for (auto it = defaults().cbegin(); it != defaults().cend(); ++it) {
        const QString& k = it.key();
        if (except.contains(k)) continue;
        bool match = false;
        for (const QString& p : prefixes) match = match || k.startsWith(p);
        if (match) setValue(k, it.value());   // valueChanged for every changed key (audio is reapplied)
    }
}

QVariantList Settings::loadServers() const {
    const QByteArray json = s_.value("servers/list").toByteArray();
    return QJsonDocument::fromJson(json).array().toVariantList();
}

void Settings::storeServers(const QVariantList& list) {
    s_.setValue("servers/list", QJsonDocument(QJsonArray::fromVariantList(list)).toJson(QJsonDocument::Compact));
    s_.sync();
    emit savedServersChanged();
}

QVariantList Settings::savedServers() const {
    QVariantList out;
    for (const QVariant& v : loadServers()) {
        QVariantMap m = v.toMap();
        m["hasPassword"] = !m.value("password").toString().isEmpty();
        m.remove("password"); // the encrypted blob never goes to QML
        out.push_back(m);
    }
    return out;
}

void Settings::saveServer(const QString& host, int port, const QString& username, const QString& password,
                          bool rememberPassword, bool autoConnect, const QString& pin, bool legacyInsecure) {
    QVariantList list = loadServers();
    QVariantMap entry;
    for (int i = 0; i < list.size(); ++i) {
        const QVariantMap m = list[i].toMap();
        if (m.value("host").toString().compare(host, Qt::CaseInsensitive) == 0 && m.value("port").toInt() == port &&
            m.value("username").toString() == username) {
            entry = m;
            list.removeAt(i);
            break;
        }
    }
    if (entry.value("name").toString().isEmpty()) entry["name"] = host;
    entry["host"] = host;
    entry["port"] = port;
    entry["username"] = username;
    entry["password"] = rememberPassword ? SecureStore::protect(password) : QString();
    entry["autoConnect"] = autoConnect && rememberPassword;
    entry["pin"] = pin;
    entry["legacyInsecure"] = legacyInsecure;
    if (autoConnect) {
        for (auto& v : list) {
            QVariantMap m = v.toMap();
            m["autoConnect"] = false;
            v = m;
        }
    }
    list.prepend(entry); // most recently used on top
    storeServers(list);
}

QString Settings::serverPin(const QString& host, int port) const {
    for (const QVariant& v : loadServers()) {
        const QVariantMap m = v.toMap();
        if (m.value("host").toString().compare(host, Qt::CaseInsensitive) == 0 && m.value("port").toInt() == port &&
            !m.value("pin").toString().isEmpty())
            return m.value("pin").toString();
    }
    return {};
}

void Settings::clearServerPin(const QString& host, int port) {
    QVariantList list = loadServers();
    bool changed = false;
    for (auto& v : list) {
        QVariantMap m = v.toMap();
        if (m.value("host").toString().compare(host, Qt::CaseInsensitive) == 0 && m.value("port").toInt() == port &&
            !m.value("pin").toString().isEmpty()) {
            m["pin"] = QString();
            v = m;
            changed = true;
        }
    }
    if (changed) storeServers(list);
}

void Settings::updateServerMeta(const QString& host, int port, const QString& username, const QString& name,
                                const QString& icon) {
    QVariantList list = loadServers();
    bool changed = false;
    for (auto& v : list) {
        QVariantMap m = v.toMap();
        if (m.value("host").toString().compare(host, Qt::CaseInsensitive) == 0 && m.value("port").toInt() == port &&
            m.value("username").toString() == username) {
            if (m.value("name").toString() != name || m.value("icon").toString() != icon) {
                m["name"] = name;
                m["icon"] = icon;
                v = m;
                changed = true;
            }
        }
    }
    if (changed) storeServers(list);
}

void Settings::removeServer(int index) {
    QVariantList list = loadServers();
    if (index < 0 || index >= list.size()) return;
    list.removeAt(index);
    storeServers(list);
}

QString Settings::serverPassword(int index) const {
    const QVariantList list = loadServers();
    if (index < 0 || index >= list.size()) return {};
    return SecureStore::unprotect(list[index].toMap().value("password").toString());
}

void Settings::setServerName(int index, const QString& name) {
    QVariantList list = loadServers();
    if (index < 0 || index >= list.size()) return;
    QVariantMap m = list[index].toMap();
    m["name"] = name.trimmed().isEmpty() ? m.value("host") : name.trimmed();
    list[index] = m;
    storeServers(list);
}

void Settings::setAutoConnect(int index, bool on) {
    QVariantList list = loadServers();
    for (int i = 0; i < list.size(); ++i) {
        QVariantMap m = list[i].toMap();
        m["autoConnect"] = on && i == index && !m.value("password").toString().isEmpty();
        list[i] = m;
    }
    storeServers(list);
}

int Settings::autoConnectIndex() const {
    const QVariantList list = loadServers();
    for (int i = 0; i < list.size(); ++i)
        if (list[i].toMap().value("autoConnect").toBool()) return i;
    return -1;
}
