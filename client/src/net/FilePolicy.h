// Local safety policy for downloaded files (AUD-CLIENT-001/002). Qt Core only; no network or disk.
//
//  - isRiskyFileName: types the operating system would RUN directly on "open". These files are not opened
//    directly from the application; they are shown in the folder (the user runs them knowingly).
//  - safeLocalFileName: makes harmless the names from the server that Windows could read as a device name
//    (CON, NUL, COM1...) or an alternate data stream (a.txt:x).
#pragma once

#include "../app/TextUtil.h"

#include <QSet>
#include <QString>

namespace sona::filepolicy {

inline QString lastSuffixLower(const QString& name) {
    QString n = name.trimmed();
    while (n.endsWith('.') || n.endsWith(' ')) n.chop(1);   // Windows ignores trailing dots/spaces: "a.exe." == "a.exe"
    const int slash = qMax(n.lastIndexOf('/'), n.lastIndexOf('\\'));
    if (slash >= 0) n = n.mid(slash + 1);
    const int dot = n.lastIndexOf('.');
    return dot < 0 ? QString() : n.mid(dot + 1).toLower();
}

// Directly executed/script/shortcut/package types (mostly Windows; .sh and .desktop Linux)
inline bool isRiskyFileName(const QString& name) {
    static const QSet<QString> risky = {
        "exe", "com", "scr", "pif", "bat", "cmd", "msi", "msp", "msix", "appx", "appxbundle", "ps1", "psm1", "psd1", "vbs",
        "vbe", "js", "jse", "wsf", "wsh", "hta", "lnk", "url", "reg", "inf", "cpl", "dll", "sys", "jar", "gadget", "msc",
        "application", "appref-ms", "settingcontent-ms", "scf", "sh", "bash", "run", "desktop", "appimage", "command",
        "workflow", "pkg", "dmg", "apk"};
    return risky.contains(lastSuffixLower(name));
}

// File name part only (path separators removed). "dosya" if empty.
inline QString safeLocalFileName(const QString& name) {
    QString n = textutil::stripBidiControls(name);   // no extension hiding (U+202E)
    const int slash = qMax(n.lastIndexOf('/'), n.lastIndexOf('\\'));
    if (slash >= 0) n = n.mid(slash + 1);
    n.replace(':', '_');   // no "a.txt:hidden" alternate data stream
    n = n.trimmed();
    while (n.endsWith('.') || n.endsWith(' ')) n.chop(1);
    if (n.isEmpty()) return QStringLiteral("dosya");
    // Windows device names: the first part before the extension (CON.txt is CON too)
    const QString stem = n.left(n.indexOf('.') < 0 ? n.size() : n.indexOf('.')).trimmed().toUpper();
    static const QSet<QString> dev = {"CON", "PRN", "AUX", "NUL", "COM0", "COM1", "COM2", "COM3", "COM4", "COM5",
                                      "COM6", "COM7", "COM8", "COM9", "LPT0", "LPT1", "LPT2", "LPT3", "LPT4",
                                      "LPT5", "LPT6", "LPT7", "LPT8", "LPT9", "CONIN$", "CONOUT$"};
    if (dev.contains(stem)) n.prepend('_');
    return n;
}

}  // namespace sona::filepolicy
