#pragma once
// So saved passwords are not kept as plain text on disk:
//   Windows : DPAPI (CryptProtectData) - only the same Windows user can decrypt
//   Others  : obfuscation with a machine specific key stream (NOT strong encryption)

#include <QString>

namespace SecureStore {
QString protect(const QString& plain);
QString unprotect(const QString& blob);
}
