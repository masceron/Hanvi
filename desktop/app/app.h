#pragma once
#include <QApplication>

QString dict_db_path();

// Whether conversions segment by word frequency (see hanvi::Segmentation); kept in settings.json.
[[nodiscard]] bool load_frequency_segmentation();
void save_frequency_segmentation(bool enabled);

struct DriveOAuthSettings {
    QString client_id;
    QString client_secret;
};

[[nodiscard]] DriveOAuthSettings load_drive_oauth_settings();
[[nodiscard]] bool save_drive_oauth_settings(const DriveOAuthSettings &oauth);

void init_style(QApplication &app);
