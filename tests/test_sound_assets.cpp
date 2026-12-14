// Embedded notification sounds: 10 original sounds decode, the default aliases exist, the removed old
// names are not in the library (AppController::soundForSlot then falls back to the default). No audio device opened.
#include "audio/SoundLibrary.h"

#include <QCoreApplication>
#include <QStandardPaths>

#include <cstdio>

int main(int argc, char** argv) {
    QStandardPaths::setTestModeEnabled(true);   // do not touch the real user profile
    QCoreApplication app(argc, argv);
    SoundLibrary lib;
    int fail = 0;
    const auto check = [&fail](bool ok, const char* what, const char* name) {
        if (!ok) { std::printf("FAILED: %s: %s\n", what, name); ++fail; }
    };
    const char* kept[] = {"Message", "Stream", "User joined", "User left", "Mute", "Unmute",
                          "Direct Message", "Stream Ended", "Reconnected", "Error"};
    for (const char* n : kept) {
        const QString id = QStringLiteral("wav:%1.wav").arg(QLatin1String(n));
        check(lib.contains(id), "eksik", n);
        const auto pcm = lib.pcm(id);
        check(pcm && !pcm->empty(), "could not decode", n);
    }
    int bundled = 0;
    for (const QVariant& v : lib.list())
        if (v.toMap().value("group").toInt() == SoundLibrary::Bundled) ++bundled;
    check(bundled == 10, "the number of embedded sounds is not 10", "list");
    for (const char* n : {"Access Allowed Tone.wav", "Bell Notification.wav", "Message Pop Alert.mp3"}) {
        const QString id = QStringLiteral("wav:%1").arg(QLatin1String(n));
        check(!lib.contains(id) && !lib.pcm(id), "an old sound is still there", n);
    }
    std::printf("%s\n", fail ? "test_sound_assets: FAIL" : "test_sound_assets: passed");
    return fail ? 1 : 0;
}
