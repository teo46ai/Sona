#include "SecureStore.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QSysInfo>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <dpapi.h>
#endif

namespace {
const QByteArray kEntropy = QByteArrayLiteral("Telsiz/v1/server-password");

QByteArray keystream(int n) {
    QByteArray key;
    QByteArray seed = QSysInfo::machineUniqueId() + kEntropy;
    int counter = 0;
    while (key.size() < n) {
        QByteArray block = seed + QByteArray::number(counter++);
        key += QCryptographicHash::hash(block, QCryptographicHash::Sha256);
    }
    key.truncate(n);
    return key;
}
}

namespace SecureStore {

QString protect(const QString& plain) {
    if (plain.isEmpty()) return {};
    const QByteArray data = plain.toUtf8();
#ifdef _WIN32
    DATA_BLOB in{DWORD(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.constData()))};
    DATA_BLOB ent{DWORD(kEntropy.size()), reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy.constData()))};
    DATA_BLOB out{};
    if (CryptProtectData(&in, L"Sona", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        QByteArray enc(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
        LocalFree(out.pbData);
        return QStringLiteral("dp1:") + QString::fromLatin1(enc.toBase64());
    }
    // AUD-AUTH-001: if DPAPI fails on Windows there is NO silent fallback to XOR obfuscation; the password is not saved
    return {};
#else
    const QByteArray ks = keystream(data.size());
    QByteArray x(data.size(), 0);
    for (int i = 0; i < data.size(); ++i) x[i] = char(data[i] ^ ks[i]);
    return QStringLiteral("x1:") + QString::fromLatin1(x.toBase64());
#endif
}

QString unprotect(const QString& blob) {
    if (blob.startsWith(QStringLiteral("dp1:"))) {
#ifdef _WIN32
        const QByteArray enc = QByteArray::fromBase64(blob.mid(4).toLatin1());
        DATA_BLOB in{DWORD(enc.size()), reinterpret_cast<BYTE*>(const_cast<char*>(enc.constData()))};
        DATA_BLOB ent{DWORD(kEntropy.size()), reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy.constData()))};
        DATA_BLOB out{};
        if (CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            QString s = QString::fromUtf8(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
            SecureZeroMemory(out.pbData, out.cbData);
            LocalFree(out.pbData);
            return s;
        }
#endif
        return {};
    }
    if (blob.startsWith(QStringLiteral("x1:"))) {
        const QByteArray x = QByteArray::fromBase64(blob.mid(3).toLatin1());
        const QByteArray ks = keystream(x.size());
        QByteArray d(x.size(), 0);
        for (int i = 0; i < x.size(); ++i) d[i] = char(x[i] ^ ks[i]);
        return QString::fromUtf8(d);
    }
    return {};
}

} // namespace SecureStore
