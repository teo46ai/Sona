// A second launch with a connection file hands the path to the running copy (isolated profile).
#include "app/SingleInstance.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <atomic>
#include <cstdio>
#include <thread>

int main(int argc, char** argv) {
    QTemporaryDir profile;
    qputenv("TELSIZ_PROFILE_DIR", profile.path().toUtf8());
    QCoreApplication app(argc, argv);
    SingleInstance first;
    if (!first.claimOrActivate()) return 2;
    QString got;
    int activations = 0;
    QObject::connect(&first, &SingleInstance::openRequested, [&](const QString& p) { got = p; });
    QObject::connect(&first, &SingleInstance::activateRequested, [&] { ++activations; });

    const QString path = QStringLiteral("C:/tmp/My Server ünlü & \"x\".sona");
    std::atomic<bool> done{false};
    bool primary = true;
    std::thread second([&] {
        SingleInstance other;
        primary = other.claimOrActivate(path);
        done = true;
    });
    QElapsedTimer clock;
    clock.start();
    while ((!done || got.isEmpty()) && clock.elapsed() < 10000) app.processEvents(QEventLoop::AllEvents, 50);
    second.join();
    const bool ok = !primary && got == path && activations == 1;
    std::printf(ok ? "TEST PASSED\n" : "TEST FAILED primary=%d activations=%d\n", primary, activations);
    return ok ? 0 : 1;
}
