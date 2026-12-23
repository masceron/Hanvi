#include <QStyleFactory>
#include <QFontDatabase>
#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QUuid>
#include <algorithm>
#include <utility>

#include "app.h"
#include "appearance.h"
#include "recent_novels.h"
#include "qt_utils.h"
#include "core/dict.h"

QString dict_db_path() {
    const QString path = QCoreApplication::applicationDirPath() + "/dict.db";
    return QFile::exists(path) ? path : "dict.db";
}

namespace {
    constexpr qsizetype recent_novel_limit = 10;
    const auto published_novels_key = QStringLiteral("drivePublishedNovels");

    // Desktop settings, beside appearance.json.
    QString settings_file_path() {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        return dir.isEmpty() ? QStringLiteral("settings.json") : dir + QStringLiteral("/settings.json");
    }

    QJsonObject read_settings() {
        QFile file(settings_file_path());
        if (!file.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(file.readAll()).object();
    }

    bool write_settings(const QJsonObject &settings) {
        const auto path = settings_file_path();
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
        QSaveFile file(path);
        const auto data = QJsonDocument(settings).toJson(QJsonDocument::Compact);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
    }

    std::vector<hanvi::TokenOverride> read_overrides(const QJsonValue &entries) {
        std::vector<hanvi::TokenOverride> overrides;
        for (const auto &value: entries.toArray()) {
            const auto fix = value.toObject();
            const auto offset = fix.value("offset").toInteger(-1);
            const auto cn = fix.value("cn").toString();
            const auto vn = fix.value("vn");
            if (offset >= 0 && !cn.isEmpty() && vn.isString()) {
                overrides.push_back({
                    .offset = static_cast<size_t>(offset), .cn = cn.toStdU16String(),
                    .vn = vn.toString().toStdU16String()
                });
            }
        }
        return overrides;
    }

    QJsonArray write_overrides(const std::vector<hanvi::TokenOverride> &fixes) {
        QJsonArray overrides;
        for (const auto &fix: fixes) {
            overrides.append(QJsonObject{
                {"offset", static_cast<qint64>(fix.offset)}, {"cn", QString::fromStdU16String(fix.cn)},
                {"vn", QString::fromStdU16String(fix.vn)}
            });
        }
        return overrides;
    }

    QList<RecentNovel> recent_novels_of(const QJsonObject &settings) {
        QList<RecentNovel> novels;
        for (const auto &entry: settings.value("recentNovels").toArray()) {
            const auto saved = entry.toObject();
            const auto path = entry.isString() ? entry.toString() : saved.value("path").toString();
            if (path.isEmpty() || std::ranges::any_of(novels, [&](const RecentNovel &n) {
                return same_novel_path(n.path, path);
            }))
                continue;
            RecentNovel novel;
            novel.path = path;
            novel.title = saved.value("title").toString();
            novel.page = std::max(0, saved.value("page").toInt());
            novel.page_length = saved.value("pageLength").toInt();
            novel.name_set_id = saved.value("nameSet").toInt(-1);
            const auto scroll = saved.value("scroll").toObject();
            novel.scroll = {
                .cn = std::max(0, scroll.value("cn").toInt()),
                .sv = std::max(0, scroll.value("sv").toInt()),
                .vn = std::max(0, scroll.value("vn").toInt())
            };
            novel.text_signature = QByteArray::fromHex(saved.value("textSignature").toString().toLatin1());
            novel.source_offset = saved.value("sourceOffset").toInteger(-1);
            if (auto fixes = read_overrides(saved.value("overrides")); !fixes.empty()) {
                novel.overrides_by_text.insert(novel.text_signature, std::move(fixes));
            }
            const auto older = saved.value("olderOverrides").toObject();
            for (auto it = older.constBegin(); it != older.constEnd(); ++it) {
                const auto signature = QByteArray::fromHex(it.key().toLatin1());
                if (signature == novel.text_signature) continue;
                if (auto fixes = read_overrides(it.value()); !fixes.empty()) {
                    novel.overrides_by_text.insert(signature, std::move(fixes));
                }
            }
            novels.append(std::move(novel));
            if (novels.size() == recent_novel_limit) break;
        }
        return novels;
    }

    bool write_recent_novels(QJsonObject &settings, const QList<RecentNovel> &novels) {
        QJsonArray entries;
        for (const auto &novel: novels) {
            QJsonObject saved{
                {"path", novel.path}, {"page", novel.page}, {"pageLength", novel.page_length},
                {"title", novel.title}, {"sourceOffset", novel.source_offset},
                {"nameSet", novel.name_set_id},
                {"scroll", QJsonObject{{"cn", novel.scroll.cn}, {"sv", novel.scroll.sv}, {"vn", novel.scroll.vn}}}
            };
            if (!novel.text_signature.isEmpty())
                saved.insert("textSignature", QString::fromLatin1(novel.text_signature.toHex()));
            QJsonObject older;
            for (auto it = novel.overrides_by_text.constBegin(); it != novel.overrides_by_text.constEnd(); ++it) {
                if (it.value().empty()) continue;
                if (it.key() == novel.text_signature) saved.insert("overrides", write_overrides(it.value()));
                else older.insert(QString::fromLatin1(it.key().toHex()), write_overrides(it.value()));
            }
            if (!older.isEmpty()) saved.insert("olderOverrides", older);
            entries.append(saved);
        }
        settings.insert("recentNovels", entries);
        return write_settings(settings);
    }

    void preserve_other_text_fixes(RecentNovel &updated, const RecentNovel &saved) {
        for (auto it = saved.overrides_by_text.constBegin(); it != saved.overrides_by_text.constEnd(); ++it) {
            // The open tab owns fixes for its version, including fixes explicitly removed there.
            if (it.key() != updated.text_signature && !updated.overrides_by_text.contains(it.key()))
                updated.overrides_by_text.insert(it.key(), it.value());
        }
    }
}

QString load_novel_open_directory() {
    const auto directory = read_settings().value(QStringLiteral("novelOpenDirectory")).toString();
    return QDir::isAbsolutePath(directory) && QDir(directory).exists() ? directory : QStringLiteral("/");
}

void save_novel_open_directory(const QString &directory) {
    auto settings = read_settings();
    const auto key = QStringLiteral("novelOpenDirectory");
    if (settings.value(key).toString() == directory) return;
    settings.insert(key, directory);
    write_settings(settings);
}

bool load_frequency_segmentation() {
    return read_settings().value(QStringLiteral("segmentation")).toString() != QLatin1String("greedy");
}

void save_frequency_segmentation(const bool enabled) {
    QJsonObject settings = read_settings();
    settings.insert(QStringLiteral("segmentation"), enabled ? QStringLiteral("frequency") : QStringLiteral("greedy"));
    write_settings(settings);
}

DriveOAuthSettings load_drive_oauth_settings() {
    const auto oauth = read_settings().value("googleDrive").toObject();
    return {oauth.value("clientId").toString().trimmed(), oauth.value("clientSecret").toString().trimmed()};
}

bool save_drive_oauth_settings(const DriveOAuthSettings &oauth) {
    auto settings = read_settings();
    settings.insert("googleDrive", QJsonObject{{"clientId", oauth.client_id}, {"clientSecret", oauth.client_secret}});
    return write_settings(settings);
}

bool same_novel_path(const QString &first, const QString &second) {
#ifdef Q_OS_WIN
    return first.compare(second, Qt::CaseInsensitive) == 0;
#else
    return first == second;
#endif
}

QList<RecentNovel> load_recent_novels() {
    return recent_novels_of(read_settings());
}

namespace {
    QList<ChapterMarker> chapter_markers_of(const QJsonArray &chapters) {
        QList<ChapterMarker> markers;
        for (const auto &value: chapters) {
            const auto chapter = value.toObject();
            const auto offset = chapter.value("offset").toInteger(-1);
            const auto title = chapter.value("title").toString().trimmed();
            if (offset >= 0 && !title.isEmpty()) markers.append({static_cast<size_t>(offset), title});
        }
        std::ranges::sort(markers, {}, &ChapterMarker::offset);
        return markers;
    }

    QJsonArray chapter_marker_entries(const QList<ChapterMarker> &markers) {
        QJsonArray entries;
        for (const auto &marker: markers) {
            entries.append(QJsonObject{{"offset", static_cast<qint64>(marker.offset)}, {"title", marker.title}});
        }
        return entries;
    }
}

QList<ChapterMarker> load_chapter_markers(const QByteArray &text_signature) {
    if (text_signature.isEmpty()) return {};
    return chapter_markers_of(read_settings().value("chapterMarkers").toObject()
        .value(QString::fromLatin1(text_signature.toHex())).toArray());
}

bool copy_chapter_markers(const QByteArray &previous_signature, const QByteArray &text_signature, size_t text_length) {
    auto settings = read_settings();
    auto stored = settings.value("chapterMarkers").toObject();
    const auto key = QString::fromLatin1(text_signature.toHex());
    if (stored.contains(key)) return true;

    auto markers = chapter_markers_of(stored.value(QString::fromLatin1(previous_signature.toHex())).toArray());
    markers.removeIf([text_length](const ChapterMarker &marker) { return marker.offset >= text_length; });
    if (markers.isEmpty()) return true;
    stored.insert(key, chapter_marker_entries(markers));
    settings.insert("chapterMarkers", stored);
    return write_settings(settings);
}

bool edit_chapter_marker(const QByteArray &text_signature, QList<ChapterMarker> &markers,
                         const size_t offset, const QString &title) {
    auto settings = text_signature.isEmpty() ? QJsonObject{} : read_settings();
    auto stored = settings.value("chapterMarkers").toObject();
    const auto key = QString::fromLatin1(text_signature.toHex());
    auto updated = text_signature.isEmpty() ? markers : chapter_markers_of(stored.value(key).toArray());
    const auto it = std::ranges::lower_bound(updated, offset, {}, &ChapterMarker::offset);
    if (it != updated.end() && it->offset == offset) {
        if (title.isEmpty()) updated.erase(it);
        else it->title = title;
    } else if (!title.isEmpty()) {
        updated.insert(it, ChapterMarker{offset, title});
    }
    if (!text_signature.isEmpty()) {
        // Keep an empty list once a version has been edited so it does not inherit old marks again.
        stored.insert(key, chapter_marker_entries(updated));
        settings.insert("chapterMarkers", stored);
        if (!write_settings(settings)) return false;
    }
    markers = std::move(updated);
    return true;
}

QByteArray novel_text_signature(const QString &text) {
    return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(text.utf16()),
                                                   text.size() * sizeof(char16_t)), QCryptographicHash::Sha256);
}

QString drive_novel_device() {
    auto settings = read_settings();
    const auto key = QStringLiteral("driveNovelDevice");
    if (const auto device = settings.value(key).toString(); !QUuid(device).isNull()) return device;
    const auto device = QUuid::createUuid().toString(QUuid::WithoutBraces);
    settings.insert(key, device);
    return write_settings(settings) ? device : QString{};
}

QStringList published_drive_novels() {
    QStringList fingerprints;
    for (const auto &value: read_settings().value(published_novels_key).toArray())
        if (value.isString()) fingerprints.append(value.toString());
    return fingerprints;
}

void remember_published_drive_novel(const QString &fingerprint) {
    auto settings = read_settings();
    auto fingerprints = settings.value(published_novels_key).toArray();
    if (fingerprints.contains(fingerprint)) return;
    fingerprints.prepend(fingerprint);
    if (fingerprints.size() > 100) fingerprints.removeLast();
    settings.insert(published_novels_key, fingerprints);
    write_settings(settings);
}

QDir drive_novel_cache() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("drive-novels");
}

bool is_cached_drive_novel(const QString &path) {
    return same_novel_path(QFileInfo(path).absolutePath(), drive_novel_cache().absolutePath());
}

QString read_cached_drive_novel(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QStringDecoder decode(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
    const QString text = decode(file.readAll());
    return decode.hasError() ? QString{} : text;
}

QJsonObject drive_novel_reading(const RecentNovel &novel, const QString &text) {
    auto offset = novel.source_offset;
    if (offset < 0) {
        const auto pages = paginate_q(text, std::clamp(novel.page_length, 1000, 50000));
        offset = pages.isEmpty()
                     ? 0
                     : pages.at(std::min<qsizetype>(novel.page, pages.size() - 1)).data() - text.constData();
    }
    const auto nameset = std::ranges::find(hanvi::name_sets, novel.name_set_id, &hanvi::NameSet::index);
    const auto title = novel.title.isEmpty() ? QFileInfo(novel.path).fileName() : novel.title;
    return {
        {"title", title}, {"offset", offset}, {"pageLength", novel.page_length},
        {"nameset", nameset == hanvi::name_sets.end() ? QString{} : to_qstring(nameset->title)},
        {"overrides", write_overrides(novel.overrides_by_text.value(novel.text_signature))},
        {"chapters", chapter_marker_entries(load_chapter_markers(novel.text_signature))}
    };
}

bool import_drive_novel(RecentNovel &novel, const QString &text, const QJsonObject &state) {
    novel.title = state.value("title").toString().trimmed().left(256);
    if (novel.title.isEmpty() || !state.value("overrides").isArray() || !state.value("chapters").isArray())
        return
                false;
    novel.page_length = std::clamp(state.value("pageLength").toInt(5000), 1000, 50000);
    novel.source_offset = std::clamp<qint64>(state.value("offset").toInteger(), 0, text.size() - 1);
    novel.text_signature = novel_text_signature(text);
    const auto name = state.value("nameset").toString();
    const auto nameset = std::ranges::find_if(hanvi::name_sets, [&](const auto &set) {
        return to_qstring(set.title) == name;
    });
    if (!name.isEmpty() && nameset != hanvi::name_sets.end()) novel.name_set_id = nameset->index;

    auto settings = read_settings();
    auto &fixes = novel.overrides_by_text[novel.text_signature];
    for (const auto &local: recent_novels_of(settings)) {
        for (const auto &fix: local.overrides_by_text.value(novel.text_signature)) {
            if (std::ranges::none_of(fixes, [&](const auto &other) {
                return other.offset == fix.offset && other.cn == fix.cn;
            }))
                fixes.push_back(fix);
        }
    }
    const auto source = q_to_u16(text);
    for (auto &fix: read_overrides(state.value("overrides"))) {
        if (fix.offset >= source.size() || !source.substr(fix.offset).starts_with(fix.cn)) continue;
        if (std::ranges::none_of(fixes, [&](const auto &other) {
            return other.offset == fix.offset && other.cn == fix.cn;
        }))
            fixes.push_back(std::move(fix));
    }
    auto stored = settings.value("chapterMarkers").toObject();
    const auto key = QString::fromLatin1(novel.text_signature.toHex());
    auto markers = chapter_markers_of(stored.value(key).toArray());
    for (auto &marker: chapter_markers_of(state.value("chapters").toArray())) {
        if (marker.offset < source.size() && std::ranges::find(markers, marker.offset, &ChapterMarker::offset) ==
            markers.end())
            markers.append(std::move(marker));
    }
    std::ranges::sort(markers, {}, &ChapterMarker::offset);
    stored.insert(key, chapter_marker_entries(markers));
    settings.insert("chapterMarkers", stored);
    return write_settings(settings);
}

bool remember_recent_novel(const RecentNovel &novel, const QString &previous_path) {
    auto settings = read_settings();
    auto novels = recent_novels_of(settings);
    auto updated = novel;
    for (const auto &saved: std::as_const(novels)) {
        if (same_novel_path(saved.path, novel.path) || same_novel_path(saved.path, previous_path))
            preserve_other_text_fixes(updated, saved);
    }
    novels.removeIf([&](const RecentNovel &n) {
        return same_novel_path(n.path, novel.path) || same_novel_path(n.path, previous_path);
    });
    novels.prepend(std::move(updated));
    if (novels.size() > recent_novel_limit) novels.removeLast();
    return write_recent_novels(settings, novels);
}

bool update_recent_novel(const RecentNovel &novel) {
    auto settings = read_settings();
    auto novels = recent_novels_of(settings);
    const auto found = std::ranges::find_if(novels, [&](const RecentNovel &n) {
        return same_novel_path(n.path, novel.path);
    });
    // Saving progress must neither reorder history nor add back removed or evicted entries.
    if (found == novels.end()) return true;
    auto updated = novel;
    preserve_other_text_fixes(updated, *found);
    *found = std::move(updated);
    return write_recent_novels(settings, novels);
}

bool remove_recent_novel(const QString &path) {
    auto settings = read_settings();
    auto novels = recent_novels_of(settings);
    novels.removeIf([&](const RecentNovel &n) { return same_novel_path(n.path, path); });
    return write_recent_novels(settings, novels);
}

void init_style(QApplication &app) {
    QApplication::setWindowIcon(QIcon(":/resources/icon.ico"));
    QApplication::setStyle(QStyleFactory::create("Fusion"));

    for (const auto *font_file: {"NotoSansSC.ttf", "NotoSans-Regular.ttf", "NotoSans-Bold.ttf"}) {
        if (const QString font_path = QCoreApplication::applicationDirPath() + "/" + font_file;
            QFile::exists(font_path)) {
            QFontDatabase::addApplicationFont(font_path);
        } else if (const QString desktop_res = QStringLiteral("desktop/resources/") + font_file;
            QFile::exists(desktop_res)) {
            QFontDatabase::addApplicationFont(desktop_res);
        } else if (const QString res = QStringLiteral("resources/") + font_file; QFile::exists(res)) {
            QFontDatabase::addApplicationFont(res);
        }
    }

    QFont app_font(QStringLiteral("Noto Sans"));
    app_font.setFamilies({QStringLiteral("Noto Sans"), QStringLiteral("Noto Sans SC")});
    app_font.setStyleHint(QFont::SansSerif);
    QApplication::setFont(app_font);

    const QString css = build_stylesheet(load_appearance().theme);

    app.setStyleSheet(css);
}
