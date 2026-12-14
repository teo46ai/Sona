#pragma once
// =============================================================================
//  Notification sound library
//   - "wav:<file>"    : sounds embedded at build time (sounds/ folder in the project root → :/sounds/)
//   - "soft:<key>"    : soft sounds synthesized in the application
//   - "theme:<t>:<o>" : event sounds of the classic sound themes
//   - "file:<file>"   : sounds added by the user (application data/sounds)
//  Decoded sounds (48 kHz stereo float) are cached in memory; each at most 6 s.
// =============================================================================

#include <QHash>
#include <QString>
#include <QVariantList>

#include <memory>
#include <vector>

class SoundLibrary {
public:
    using Pcm = std::shared_ptr<const std::vector<float>>;
    enum Group { Bundled = 0, Soft = 1, Themes = 2, Custom = 3 };

    SoundLibrary();

    // [{id, title, group, groupName, custom}] — groups in order
    const QVariantList& list() const { return list_; }
    bool contains(const QString& id) const { return titles_.contains(id); }
    QString title(const QString& id) const { return titles_.value(id); }

    // Decoded sound (cached). nullptr if not found/undecodable
    Pcm pcm(const QString& id);

    // Add a user sound: copies the file into the library folder, checks it decodes. New id or "" (error)
    QString importFile(const QString& path, QString* error);
    bool removeCustom(const QString& id);
    static QString customDir();

    void retranslate() { rebuild(); }   // group/sound names are rebuilt for the language (decoded sound cache stays)

private:
    void rebuild();
    Pcm decodeBytes(const QByteArray& bytes) const;

    QVariantList list_;
    QHash<QString, QString> titles_;
    QHash<QString, Pcm> cache_;
};
