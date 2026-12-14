#include "SoundLibrary.h"

#include "SoundSynth.h"
#include "miniaudio.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kRate = 48000;
constexpr size_t kMaxFrames = size_t(kRate) * 6;   // en fazla 6 sn (bildirim sesi)
const QStringList kExts = {"wav", "mp3", "flac"};

QString niceTitle(const QString& fileName) {
    QString t = QFileInfo(fileName).completeBaseName();
    t.replace('_', ' ');
    return t.trimmed().isEmpty() ? fileName : t.trimmed();
}

const char* eventTitle(int e) {
    switch (e) {
    case 7: return QT_TRANSLATE_NOOP("SoundLibrary", "Mesaj");
    case 8: return QT_TRANSLATE_NOOP("SoundLibrary", "Bahsetme");
    case 0: return QT_TRANSLATE_NOOP("SoundLibrary", "Katılma");
    case 6: return QT_TRANSLATE_NOOP("SoundLibrary", "Yayın");
    case 4: return QT_TRANSLATE_NOOP("SoundLibrary", "Bağlanma");
    default: return "";
    }
}
const char* themeTitle(int t) {
    static const char* n[] = {QT_TRANSLATE_NOOP("Sound", "Yumuşak çan"), QT_TRANSLATE_NOOP("Sound", "Modern"), QT_TRANSLATE_NOOP("Sound", "Kristal"), QT_TRANSLATE_NOOP("Sound", "Damla"), QT_TRANSLATE_NOOP("Sound", "Klasik")};
    return n[std::clamp(t, 0, 4)];
}
} // namespace

SoundLibrary::SoundLibrary() { rebuild(); }

QString SoundLibrary::customDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/sounds";
}

void SoundLibrary::rebuild() {
    list_.clear();
    titles_.clear();
    QCollator coll;
    coll.setNumericMode(true);
    coll.setCaseSensitivity(Qt::CaseInsensitive);
    auto add = [this](const QString& id, const QString& title, Group g, const QString& groupName) {
        titles_.insert(id, title);
        list_.append(QVariantMap{{"id", id}, {"title", title}, {"group", int(g)}, {"groupName", groupName},
                                 {"custom", g == Custom}});
    };

    // 1) embedded sounds
    QStringList bundled = QDir(":/sounds").entryList(QDir::Files);
    std::sort(bundled.begin(), bundled.end(), [&](const QString& a, const QString& b) { return coll.compare(a, b) < 0; });
    for (const QString& f : bundled)
        if (kExts.contains(QFileInfo(f).suffix().toLower())) add("wav:" + f, niceTitle(f), Bundled, QObject::tr("Sona sesleri"));

    // 2) soft synthesized sounds
    const auto& soft = sound::softCatalog();
    for (const auto& s : soft)
        add(QStringLiteral("soft:") + s.key, QCoreApplication::translate("Sound", s.title), Soft, QObject::tr("Yumuşak sesler"));

    // 3) klasik temalar (her temadan olay sesleri)
    for (int t = 0; t < sound::kThemeCount; ++t)
        for (int e : {7, 8, 0, 6, 4})
            add(QStringLiteral("theme:%1:%2").arg(t).arg(e),
                QStringLiteral("%1 · %2").arg(QCoreApplication::translate("Sound", themeTitle(t)), QCoreApplication::translate("SoundLibrary", eventTitle(e))),
                Themes, QObject::tr("Ses temaları"));

    // 4) sounds added by the user
    QStringList custom = QDir(customDir()).entryList(QDir::Files);
    std::sort(custom.begin(), custom.end(), [&](const QString& a, const QString& b) { return coll.compare(a, b) < 0; });
    for (const QString& f : custom)
        if (kExts.contains(QFileInfo(f).suffix().toLower())) add("file:" + f, niceTitle(f), Custom, QObject::tr("Eklediklerin"));
}

SoundLibrary::Pcm SoundLibrary::decodeBytes(const QByteArray& bytes) const {
    if (bytes.isEmpty()) return nullptr;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, kRate);
    ma_uint64 frames = 0;
    void* data = nullptr;
    if (ma_decode_memory(bytes.constData(), size_t(bytes.size()), &cfg, &frames, &data) != MA_SUCCESS || !data || frames == 0) {
        if (data) ma_free(data, nullptr);
        return nullptr;
    }
    const size_t n = size_t(std::min<ma_uint64>(frames, kMaxFrames));
    auto out = std::make_shared<std::vector<float>>(static_cast<const float*>(data), static_cast<const float*>(data) + n * 2);
    ma_free(data, nullptr);
    // if a long file was cut, end it softly
    if (frames > kMaxFrames) {
        const size_t fade = kRate / 5;
        for (size_t i = 0; i < fade; ++i) {
            const float g = float(i) / float(fade);
            (*out)[(n - 1 - i) * 2] *= g;
            (*out)[(n - 1 - i) * 2 + 1] *= g;
        }
    }
    // drop leading silence (so the notification is not late)
    size_t lead = 0;
    while (lead < n && std::fabs((*out)[lead * 2]) < 1e-3f && std::fabs((*out)[lead * 2 + 1]) < 1e-3f) ++lead;
    if (lead > 0 && lead < n) out->erase(out->begin(), out->begin() + std::ptrdiff_t(lead * 2));
    // level: peak ≈0.4 (similar perceived loudness to the synth sounds), amplify at most 4x
    float peak = 0;
    for (float v : *out) peak = std::max(peak, std::fabs(v));
    if (peak > 1e-5f) {
        const float g = std::min(4.0f, 0.4f / peak);
        for (float& v : *out) v *= g;
    }
    return out;
}

SoundLibrary::Pcm SoundLibrary::pcm(const QString& id) {
    if (auto it = cache_.constFind(id); it != cache_.constEnd()) return it.value();
    Pcm p;
    if (id.startsWith("wav:")) {
        QFile f(":/sounds/" + id.mid(4));
        if (f.open(QIODevice::ReadOnly)) p = decodeBytes(f.readAll());
    } else if (id.startsWith("file:")) {
        QFile f(customDir() + "/" + QFileInfo(id.mid(5)).fileName());
        if (f.open(QIODevice::ReadOnly) && f.size() < 64ll * 1024 * 1024) p = decodeBytes(f.readAll());
    } else if (id.startsWith("soft:")) {
        const QString key = id.mid(5);
        const auto& soft = sound::softCatalog();
        for (size_t i = 0; i < soft.size(); ++i)
            if (key == QLatin1String(soft[i].key)) p = std::make_shared<std::vector<float>>(sound::synthesizeSoft(int(i)));
    } else if (id.startsWith("theme:")) {
        const int t = id.section(':', 1, 1).toInt(), e = id.section(':', 2, 2).toInt();
        if (e >= 0 && e <= 8)
            p = std::make_shared<std::vector<float>>(
                sound::synthesize(sound::Event(e), sound::Theme(std::clamp(t, 0, sound::kThemeCount - 1)), 1.0f));
    }
    if (p && p->empty()) p.reset();
    if (p) cache_.insert(id, p);
    return p;
}

QString SoundLibrary::importFile(const QString& path, QString* error) {
    QFile src(path);
    if (!src.open(QIODevice::ReadOnly)) { if (error) *error = QObject::tr("Dosya açılamadı"); return {}; }
    if (src.size() > 64ll * 1024 * 1024) { if (error) *error = QObject::tr("Dosya çok büyük (en fazla 64 MB)"); return {}; }
    const QByteArray bytes = src.readAll();
    Pcm p = decodeBytes(bytes);
    if (!p) { if (error) *error = QObject::tr("Ses dosyası çözülemedi (WAV, MP3 ya da FLAC olmalı)"); return {}; }
    QDir().mkpath(customDir());
    const QFileInfo fi(path);
    QString name = fi.fileName();
    for (int i = 2; QFile::exists(customDir() + "/" + name); ++i)
        name = fi.completeBaseName() + QStringLiteral(" (%1).").arg(i) + fi.suffix();
    QFile dst(customDir() + "/" + name);
    if (!dst.open(QIODevice::WriteOnly) || dst.write(bytes) != bytes.size()) {
        if (error) *error = QObject::tr("Ses kaydedilemedi");
        return {};
    }
    dst.close();
    const QString id = "file:" + name;
    cache_.insert(id, p);
    rebuild();
    return id;
}

bool SoundLibrary::removeCustom(const QString& id) {
    if (!id.startsWith("file:")) return false;
    const bool ok = QFile::remove(customDir() + "/" + QFileInfo(id.mid(5)).fileName());
    cache_.remove(id);
    rebuild();
    return ok;
}
