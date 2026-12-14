#pragma once
// Update leftovers at startup: hand a half done install to the updater, write the health confirmation, clean temporaries.

#include <QString>
#include <QStringList>

namespace updatestartup {

struct Args {
    QString healthToken;            // --update-health=<32 hex>
    quint64 rolledBackSequence = 0; // --update-rolledback=<sequence>
};
Args parse(const QStringList& arguments);

// true: the updater was started for a half done install, this process must exit. Call AFTER the single instance lock.
bool recoverIfNeeded(const Args& args);
void writeHealth(const QString& token);   // repeated call is harmless

}  // namespace updatestartup
