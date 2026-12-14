#pragma once
// Persistent settings (QSettings) + saved servers

#include <QObject>
#include <QSettings>
#include <QVariant>
#include <QVariantList>

class Settings : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList savedServers READ savedServers NOTIFY savedServersChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
public:
    explicit Settings(QObject* parent = nullptr);

    Q_INVOKABLE QVariant value(const QString& key) const;
    Q_INVOKABLE void setValue(const QString& key, const QVariant& v);
    // "Restore defaults" per page: keys starting with one of the prefixes and present in defaults() (except except)
    // return to the default. Key names do not change; old ini files are unaffected.
    Q_INVOKABLE void resetToDefaults(const QStringList& prefixes, const QStringList& except = {});
    // For QML bindings: get(appSettings.revision, key) -> re-evaluated on every change
    Q_INVOKABLE QVariant get(int revision, const QString& key) const { Q_UNUSED(revision); return value(key); }
    int revision() const { return revision_; }

    // Saved servers: [{name, host, port, username, hasPassword, autoConnect, pin, legacyInsecure}]
    QVariantList savedServers() const;
    void saveServer(const QString& host, int port, const QString& username, const QString& password,
                    bool rememberPassword, bool autoConnect, const QString& pin, bool legacyInsecure);
    // Fingerprint saved earlier for the same address (empty if none)
    QString serverPin(const QString& host, int port) const;
    void clearServerPin(const QString& host, int port);   // explicit user action: deletes the saved fingerprint
    Q_INVOKABLE void removeServer(int index);
    // on connect the server's name/icon is written to the saved list (the connect screen shows the name instead of the address)
    void updateServerMeta(const QString& host, int port, const QString& username, const QString& name, const QString& icon);
    Q_INVOKABLE QString serverPassword(int index) const;
    Q_INVOKABLE void setServerName(int index, const QString& name);
    Q_INVOKABLE void setAutoConnect(int index, bool on);
    int autoConnectIndex() const;

signals:
    void valueChanged(const QString& key);
    void revisionChanged();
    void savedServersChanged();

private:
    QVariantList loadServers() const;
    void storeServers(const QVariantList& list);

    mutable QSettings s_;
    int revision_ = 0;
};
