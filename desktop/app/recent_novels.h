#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>

#include "core/aligned_document.h"

struct SavedScroll {
    int cn = 0;
    int sv = 0;
    int vn = 0;
};

struct ChapterMarker {
    size_t offset;
    QString title;
};

struct RecentNovel {
    QString path;
    int page = 0;
    int page_length = 0;
    SavedScroll scroll;
    int name_set_id = -1;
    QByteArray text_signature;
    // Each fix uses offsets into one exact version of the normalized source.
    QMap<QByteArray, std::vector<hanvi::TokenOverride> > overrides_by_text;
};

[[nodiscard]] bool same_novel_path(const QString &first, const QString &second);

[[nodiscard]] QList<RecentNovel> load_recent_novels();

[[nodiscard]] bool remember_recent_novel(const RecentNovel &novel, const QString &previous_path = {});

[[nodiscard]] bool update_recent_novel(const RecentNovel &novel);

[[nodiscard]] bool remove_recent_novel(const QString &path);

[[nodiscard]] QList<ChapterMarker> load_chapter_markers(const QByteArray &text_signature);

[[nodiscard]] bool copy_chapter_markers(const QByteArray &previous_signature, const QByteArray &text_signature,
                                        size_t text_length);

[[nodiscard]] bool edit_chapter_marker(const QByteArray &text_signature, QList<ChapterMarker> &markers,
                                       size_t offset, const QString &title);
