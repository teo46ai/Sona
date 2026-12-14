#include "ActivityHost.h"
#include "Fonts.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>

namespace {
#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kPathCs = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kPathCs = Qt::CaseSensitive;
#endif

bool under(const QString& path, const QString& dir) {
    return !dir.isEmpty() && (path.compare(dir, kPathCs) == 0 || path.startsWith(dir + "/", kPathCs));
}

class DenyReply : public QNetworkReply {
public:
    DenyReply(const QNetworkRequest& req, QObject* parent) : QNetworkReply(parent) {
        setRequest(req);
        setUrl(req.url());
        open(ReadOnly);
        setError(ContentAccessDenied, QCoreApplication::translate("ActivityHost", "Etkinlikler ağa erişemez"));
        setFinished(true);
        QMetaObject::invokeMethod(this, [this] {
            emit errorOccurred(error());
            emit finished();
        }, Qt::QueuedConnection);
    }
    void abort() override {}
    qint64 readData(char*, qint64) override { return -1; }
};

class DenyNam : public QNetworkAccessManager {
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    QNetworkReply* createRequest(Operation, const QNetworkRequest& req, QIODevice*) override { return new DenyReply(req, this); }
};
}  // namespace

QNetworkAccessManager* ActivityDenyNetwork::create(QObject* parent) { return new DenyNam(parent); }

ActivityUrlGuard::ActivityUrlGuard(const QStringList& readableDirs, const QString& qtQmlDir) {
    for (const QString& d : readableDirs)
        if (!d.isEmpty()) dirs_ << QDir::cleanPath(d);
    qmlDir_ = QDir::cleanPath(qtQmlDir);
}

// Allowed Qt modules (rel: path relative to the qml root). Every module not listed is off; in particular
// QtQuick.Dialogs, QtQuick.LocalStorage, QtCore, QtNetwork, QtMultimedia, Qt.labs, QtTest.
bool ActivityUrlGuard::moduleAllowed(const QString& rel) {
    static const char* kTrees[] = {"QtQuick/Controls", "QtQuick/Templates", "QtQuick/Layouts",  "QtQuick/Shapes",
                                   "QtQuick/Particles", "QtQuick/Effects",   "QtQuick/Window",   "QtQml/Base",
                                   "QtQml/Models",      "QtQml/WorkerScript", "QML"};
    for (const char* t : kTrees) {
        const QString tree = QLatin1String(t);
        if (rel == tree || rel.startsWith(tree + "/")) return true;
    }
    // the root files of QtQuick and QtQml (qmldir, plugin), not their submodules
    for (const char* r : {"QtQuick", "QtQml"}) {
        const QString root = QLatin1String(r);
        if (rel == root) return true;
        if (rel.startsWith(root + "/") && rel.indexOf('/', root.size() + 1) < 0) {
            const QString leaf = rel.mid(root.size() + 1);
            if (leaf == "qmldir" || leaf.contains('.')) return true;
        }
    }
    return false;
}

bool ActivityUrlGuard::allowed(const QUrl& url) const {
    const QString scheme = url.scheme();
    if (scheme.isEmpty()) return url.isRelative() && url.path().isEmpty();   // empty address
    if (scheme == "data") return true;
    if (scheme == "image") return url.host() == "icon" || url.host() == "profile" || url.host() == "glow";
    if (scheme == "qrc") {
        const QString p = QDir::cleanPath(url.path());
        if (p == "/qt/qml" || p == "/qt/qml/Telsiz" || p.startsWith("/qt/qml/Telsiz/")) return true;
        static const QString imports = "/qt-project.org/imports";
        if (p == imports) return true;
        if (p.startsWith(imports + "/")) return moduleAllowed(p.mid(imports.size() + 1));
        return p.startsWith("/qt-project.org/");
    }
    if (scheme != "file" || !url.host().isEmpty()) return false;   // rejected, UNC (file://server/share) included
    const QString p = QDir::cleanPath(url.toLocalFile());
    for (const QString& d : dirs_)
        if (under(p, d)) return true;
    if (p.compare(qmlDir_, kPathCs) == 0) return true;
    return under(p, qmlDir_) && moduleAllowed(p.mid(qmlDir_.size() + 1));
}

QUrl ActivityUrlGuard::intercept(const QUrl& url, DataType type) {
    if (allowed(url)) return url;
    // Module lookup also probes qmldir candidates that do not exist. Blocking them looks like a "remote file" to the loader
    // and breaks the import; a missing file has nothing to read anyway. UNC addresses are never probed.
    if (type == QmldirFile) {
        const bool local = url.scheme() == "file" && url.host().isEmpty();
        if ((local && !QFileInfo::exists(url.toLocalFile())) ||
            (url.scheme() == "qrc" && !QFileInfo::exists(":" + url.path())))
            return url;
    }
    return QUrl(QStringLiteral("blocked:/"));
}

const char* const ActivityHost::kGuardedSchemes[5] = {"file", "blocked", "data", "qrc", "image"};

ActivityHost::ActivityHost(QObject* parent) : QObject(parent) {}

void ActivityHost::guardDesktop(bool on) {
    if (on == guarding_) return;
    guarding_ = on;
    for (const char* s : kGuardedSchemes) {
        if (on) QDesktopServices::setUrlHandler(s, this, "openRequested");
        else QDesktopServices::unsetUrlHandler(s);
    }
}

void ActivityHost::openRequested(const QUrl& url) {
    // The application's own "open file/folder" requests pass; activity files and other schemes do not
    if (url.scheme() == "file" && url.host().isEmpty()) {
        const QString p = QDir::cleanPath(url.toLocalFile());
        bool own = false;
        for (const QString& d : noOpen_) own |= under(p, d);
        if (!own) {
            guardDesktop(false);
            QDesktopServices::openUrl(url);
            guardDesktop(true);
            return;
        }
    }
    qWarning("etkinlik: bağlantı/dosya açma isteği engellendi");
    emit openBlocked(url);
}

ActivityHost::~ActivityHost() {
    guardDesktop(false);
    if (qApp) qApp->removeEventFilter(this);
    delete item_.data();   // activity first, then the wrapper window, the engine last
    delete view_.data();
    engine_.reset();
}

bool ActivityHost::load(const Config& cfg, const QString& entry) {
    const QString qtQml = QDir::cleanPath(QLibraryInfo::path(QLibraryInfo::QmlImportsPath));
    guard_ = std::make_unique<ActivityUrlGuard>(QStringList{cfg.packageDir, cfg.sessionDir}, qtQml);
    noOpen_ = {QDir::cleanPath(cfg.packageDir), QDir::cleanPath(cfg.sessionDir), qtQml};
    guardDesktop(true);   // before activity code runs
    engine_ = std::make_unique<QQmlEngine>();
    // Extra import paths from environment variables/the application folder are not used. qrc paths are added with
    // addImportPath (setImportPathList does not convert the "qrc:" form).
    engine_->setImportPathList({qtQml});
    engine_->addImportPath(QStringLiteral("qrc:/qt-project.org/imports"));
    engine_->addImportPath(QStringLiteral("qrc:/qt/qml"));
    engine_->addUrlInterceptor(guard_.get());
    engine_->setNetworkAccessManagerFactory(&deny_);
    engine_->setOfflineStoragePath(cfg.packageDir + "/.yok");
    // The shared Telsiz components (Avatar) use the text helper
    engine_->rootContext()->setContextProperty("typography", new Typography(engine_.get()));
    engine_->rootContext()->setContextProperty("activity", cfg.api);
    engine_->rootContext()->setContextProperty("app", cfg.app);
    if (cfg.prepare) cfg.prepare(engine_.get());

    view_ = new QQuickView(engine_.get(), nullptr);
    view_->setResizeMode(QQuickView::SizeRootObjectToView);
    view_->setFlags(Qt::FramelessWindowHint);
    view_->resize(640, 480);
    QQuickItem* parentItem = view_->contentItem();
    if (!cfg.wrapper.isEmpty()) {
        view_->setSource(cfg.wrapper);
        if (!view_->rootObject()) {
            for (const QQmlError& e : view_->errors()) qWarning("etkinlik sarmalayıcı: %s", qPrintable(e.toString()));
            error_ = tr("etkinlik alanı kurulamadı");
            return false;
        }
        parentItem = view_->rootObject();
    }

    QQmlComponent comp(engine_.get(), QUrl::fromLocalFile(cfg.packageDir + "/" + entry), QQmlComponent::PreferSynchronous);
    if (comp.isLoading()) {
        error_ = tr("giriş dosyası yüklenemedi");
        return false;
    }
    QObject* obj = comp.isReady() ? comp.create(engine_->rootContext()) : nullptr;
    auto* item = qobject_cast<QQuickItem*>(obj);
    if (!item) {
        for (const QQmlError& e : comp.errors()) {
            qWarning("etkinlik QML hatası: %s", qPrintable(e.toString()));
            if (error_.isEmpty())
                error_ = QString("%1:%2 %3").arg(QFileInfo(e.url().toLocalFile()).fileName()).arg(e.line()).arg(e.description());
        }
        if (obj) {
            delete obj;
            error_ = tr("giriş dosyası bir Item olmalı");
        }
        return false;
    }
    QQmlEngine::setObjectOwnership(item, QQmlEngine::CppOwnership);
    item_ = item;
    item_->setParentItem(parentItem);
    connect(parentItem, &QQuickItem::widthChanged, this, &ActivityHost::fit);
    connect(parentItem, &QQuickItem::heightChanged, this, &ActivityHost::fit);
    fit();
    qApp->installEventFilter(this);
    return true;
}

void ActivityHost::retranslate() {
    if (engine_) engine_->retranslate();
}

void ActivityHost::fit() {
    if (!item_ || !item_->parentItem()) return;
    item_->setPosition(QPointF(0, 0));
    item_->setSize(item_->parentItem()->size());
}

QWindow* ActivityHost::window() const { return view_.data(); }

void ActivityHost::hideWindow() {
    if (view_) view_->hide();
}

// An activity cannot open its own top level window (fake dialogs): windows of its engine are closed
bool ActivityHost::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::Show && o != view_.data() && o->isWindowType() && engine_ && qmlEngine(o) == engine_.get()) {
        QPointer<QObject> w(o);
        QMetaObject::invokeMethod(this, [w] {
            if (w) {
                qWarning("etkinlik: ayrı pencere açmaya izin verilmiyor");
                QMetaObject::invokeMethod(w.data(), "close");
            }
        }, Qt::QueuedConnection);
    }
    return QObject::eventFilter(o, e);
}
