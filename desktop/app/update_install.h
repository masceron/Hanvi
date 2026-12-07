#pragma once

#include <QString>

class QObject;
class QDir;

qint64 portable_build_number(const QDir &directory);

bool decompress_update_archive(const QString &compressed, const QString &tar);

// The detached Hanvi in the staged package applies the update and starts the installed one.
int apply_staged_update();

QString recover_update_startup(bool &restarting);

QString finish_update_startup(QObject *context);
