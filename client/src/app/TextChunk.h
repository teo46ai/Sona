#pragma once
// =============================================================================
//  Text splitting helper
//  The chat text field of the protocol is limited in UTF-8 BYTES (kMaxChatLength).
//  QString::left()/mid() count UTF-16 units, so with CJK and emoji text
//  the limit is exceeded and ControlClient cuts the text in the middle (data loss + broken UTF-8).
//  This helper splits by the UTF-8 byte limit and an optional UTF-16 unit
//  limit, always at a code point boundary.
// =============================================================================

#include <QByteArray>
#include <QString>
#include <QStringList>

inline QStringList chunkUtf8(const QString& text, int maxBytes, int maxUnits = 1500) {
    QStringList out;
    if (text.isEmpty()) return out;
    if (maxBytes <= 0) maxBytes = 1;
    if (maxUnits <= 0) maxUnits = 1;

    const QByteArray utf8 = text.toUtf8();
    int start = 0;
    while (start < utf8.size()) {
        int bytes = 0, units = 0;
        int i = start;
        while (i < utf8.size()) {
            const unsigned char c = static_cast<unsigned char>(utf8.at(i));
            int seq = 1;
            if (c < 0x80) seq = 1;
            else if ((c >> 5) == 0x6) seq = 2;
            else if ((c >> 4) == 0xE) seq = 3;
            else if ((c >> 3) == 0x1E) seq = 4;
            const int u = seq == 4 ? 2 : 1;   // a 4 byte code point is 2 UTF-16 units
            // The first code point is taken whole even if the limit is smaller than one code point:
            // otherwise the UTF-8 sequence is split and U+FFFD is produced.
            if (i > start && (bytes + seq > maxBytes || units + u > maxUnits)) break;
            i += seq;
            bytes += seq;
            units += u;
        }
        out << QString::fromUtf8(utf8.constData() + start, i - start);
        start = i;
    }
    return out;
}
