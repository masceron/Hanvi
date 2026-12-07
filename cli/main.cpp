#include <algorithm>
#include <cctype>
#include <iostream>
#include <print>
#include <vector>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QSet>
#include <QtConcurrentMap>

#include "core/converter.h"
#include "core/dict.h"
#include "core/structures.h"
#include "core/unicode_utils.h"
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
    QString sanitize_filename_part(const QString &name) {
        QString cleaned;
        cleaned.reserve(name.size());
        static constexpr QStringView invalid_chars = uR"(<>:"/\|?*)";
        for (const QChar ch: name) {
            if (ch.unicode() < 0x20 || ch.unicode() == 0x7F || invalid_chars.contains(ch)) {
                cleaned.append(u' ');
            } else {
                cleaned.append(ch);
            }
        }
        cleaned = cleaned.simplified();
        while (!cleaned.isEmpty() && (cleaned.back() == u'.' || cleaned.back() == u' ')) {
            cleaned.chop(1);
        }
        return cleaned;
    }

    QString convert_filename_stem(const QString &stem) {
        if (stem.isEmpty()) return QStringLiteral("converted");
        const std::u16string stem_u16 = stem.toStdU16String();
        if (hanvi::count_chinese_chars(stem_u16) == 0) return stem;

        const QString converted = QString::fromStdU16String(convert_plain(normalize_text(stem_u16)));
        if (QString safe = sanitize_filename_part(converted); !safe.isEmpty()) return safe;
        if (QString fallback = sanitize_filename_part(stem); !fallback.isEmpty()) return fallback;
        return stem;
    }

    QString filename_key(const QString &name) {
#ifdef Q_OS_WIN
        return name.toLower();
#else
        return name;
#endif
    }
}

int main(int argc, char *argv[]) {
#ifdef Q_OS_WIN
    SetConsoleOutputCP(65001);
#endif

    const QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("Hanvi-CLI");
    QCoreApplication::setApplicationVersion("1.0");

    QCommandLineParser parser;
    parser.setApplicationDescription("Convert Chinese text to Vietnamese via CLI.");
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption input_option_folder(QStringList() << "i" << "input",
                                                 "Read all files from <folder>.", "folder");
    parser.addOption(input_option_folder);

    const QCommandLineOption name_set_used(QStringList() << "n" << "nameset",
                                           "Use the specified nameset if exists.", "nameset");
    parser.addOption(name_set_used);

    const QCommandLineOption output_option_folder(QStringList() << "o" << "output",
                                                  "Write all files to <folder>.", "folder");
    parser.addOption(output_option_folder);

    const QCommandLineOption job_number(QStringList() << "j" << "jobs",
                                        "Number of conversion jobs, default 0 (all).", "jobs", "0");
    parser.addOption(job_number);

    const QCommandLineOption segmentation_option(QStringList() << "s" << "segmentation",
                                                 "Word segmentation: frequency (default) or greedy.", "mode",
                                                 "frequency");
    parser.addOption(segmentation_option);

    if (!parser.parse(QCoreApplication::arguments())) {
        std::println(stderr, "Error: {}", parser.errorText().toStdString());
        return 1;
    }

    if (parser.isSet("help")) {
        std::println("{}", parser.helpText().toStdString());
        return 0;
    }

    if (parser.isSet("version")) {
        std::println("Hanvi-CLI 1.0");
        return 0;
    }

    if (!parser.isSet(input_option_folder) || !parser.isSet(output_option_folder)) {
        std::println(stderr, "Error: Both -i and -o must be specified.");
        return 1;
    }

    const QString segmentation_mode = parser.value(segmentation_option).toLower();
    if (segmentation_mode != "greedy" && segmentation_mode != "frequency") {
        std::println(stderr, "Error: --segmentation must be greedy or frequency.");
        return 1;
    }

    QDir inDir(parser.value(input_option_folder));
    const QDir out_dir(parser.value(output_option_folder));

    if (!inDir.exists()) {
        std::println(stderr, "Error: Input folder does not exist: {}", inDir.absolutePath().toStdString());
        return 1;
    }

    if (!out_dir.exists()) {
        if (!out_dir.mkpath(".")) {
            std::println(stderr, "Error: Could not create output folder: {}", out_dir.absolutePath().toStdString());
            return 1;
        }
    }

    QElapsedTimer timer_dict;
    timer_dict.start();

    std::print("Loading dictionaries...");
    std::fflush(stdout);

    if (const QString opencc = QCoreApplication::applicationDirPath() + "/opencc/t2s.json"; QFile::exists(opencc)) {
        init_opencc(opencc.toLocal8Bit().toStdString());
    }
    load_dict();

    std::println(" {}s.", static_cast<double>(timer_dict.elapsed()) / 1000);
    std::fflush(stdout);

    if (segmentation_mode == "greedy") {
        hanvi::segmentation = Segmentation::Greedy;
    } else if (!frequency_segmentation_available()) {
        std::println(stderr, "This dictionary has no segment weights; segmenting greedily.");
    }

    if (const int jobs = parser.value(job_number).toInt(); jobs > 0) {
        QThreadPool::globalInstance()->setMaxThreadCount(jobs);
    }

    if (const auto set_specified = parser.value(name_set_used); !set_specified.isEmpty()) {
        const auto set_chosen = std::ranges::find_if(name_sets, [&](const NameSet &name_set) {
            return QString::fromUtf16(name_set.title.data(), static_cast<qsizetype>(name_set.title.size())).compare(
                       set_specified, Qt::CaseInsensitive) == 0;
        });
        if (set_chosen == name_sets.end()) {
            std::println(stderr, "Cannot find the specified nameset: {}. Ignoring...", set_specified.toStdString());
        } else {
            const auto &[index, title] = *set_chosen;
            load_name_set(index);
        }
    }

    QStringList filters;
    filters << "*.txt";
    inDir.setNameFilters(filters);
    const QFileInfoList files = inDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);

    if (files.isEmpty()) {
        std::println("Warning: No .txt files found in {}", inDir.absolutePath().toStdString());
        return 0;
    }

    struct ConversionJob {
        QFileInfo input;
        QString stem;
        QString out_name;
        bool batch_duplicate = false;
        bool exists_on_disk = false;
    };

    std::vector<ConversionJob> conversion_jobs;
    conversion_jobs.reserve(static_cast<size_t>(files.size()));
    QSet<QString> seen_names;
    bool has_batch_duplicates = false;
    bool has_existing_conflicts = false;

    for (const QFileInfo &file_info: files) {
        const QString stem = convert_filename_stem(file_info.completeBaseName());
        const QString out_name = stem + QStringLiteral(".txt");
        const QString key = filename_key(out_name);

        const bool batch_dup = seen_names.contains(key);
        if (!batch_dup) seen_names.insert(key);
        const bool exists = QFileInfo::exists(out_dir.filePath(out_name));

        has_batch_duplicates |= batch_dup;
        has_existing_conflicts |= exists;
        conversion_jobs.push_back({
            .input = file_info,
            .stem = stem,
            .out_name = out_name,
            .batch_duplicate = batch_dup,
            .exists_on_disk = exists,
        });
    }

    if (has_batch_duplicates || has_existing_conflicts) {
        std::println(stderr, "Duplicate output filenames detected:");
        constexpr size_t max_listed = 25;
        size_t listed = 0;
        size_t total_conflicts = 0;
        for (const auto &job: conversion_jobs) {
            if (!job.batch_duplicate && !job.exists_on_disk) continue;
            total_conflicts++;
            if (listed >= max_listed) continue;
            listed++;
            const char *reason = (job.batch_duplicate && job.exists_on_disk)
                                     ? "duplicate in batch and already exists in output"
                                     : job.batch_duplicate
                                           ? "duplicate in batch"
                                           : "already exists in output";
            std::println(stderr, "  {} -> {} ({})",
                         job.input.fileName().toStdString(),
                         job.out_name.toStdString(),
                         reason);
        }
        if (total_conflicts > max_listed) {
            std::println(stderr, "  ... and {} more.", total_conflicts - max_listed);
        }

        if (!has_batch_duplicates) {
            std::print(
                stderr,
                "Choose action: [o]verwrite existing, [r]ename (add suffix), [s]kip existing, [a]bort (default: a): ");
        } else {
            std::print(
                stderr, "Choose action: [r]ename duplicates (add suffix), [s]kip duplicates, [a]bort (default: a): ");
        }
        std::fflush(stdout);
        std::fflush(stderr);

        std::string line;
        std::getline(std::cin, line);
        char choice = 'a';
        for (const unsigned char ch: line) {
            if (!std::isspace(ch)) {
                choice = static_cast<char>(std::tolower(ch));
                break;
            }
        }

        if (choice == 'o' && !has_batch_duplicates) {
            // Proceed and overwrite existing files.
        } else if (choice == 'r') {
            QSet<QString> used_keys;
            for (auto &job: conversion_jobs) {
                QString candidate = job.stem + QStringLiteral(".txt");
                if (used_keys.contains(filename_key(candidate)) ||
                    QFileInfo::exists(out_dir.filePath(candidate))) {
                    int suffix = 1;
                    do {
                        candidate = job.stem + QStringLiteral("_%1.txt").arg(suffix++);
                    } while (used_keys.contains(filename_key(candidate)) ||
                             QFileInfo::exists(out_dir.filePath(candidate)));
                }
                used_keys.insert(filename_key(candidate));
                job.out_name = candidate;
            }
        } else if (choice == 's') {
            std::erase_if(conversion_jobs, [](const ConversionJob &job) {
                return job.batch_duplicate || job.exists_on_disk;
            });
            if (conversion_jobs.empty()) {
                std::println("No files left to process.");
                return 0;
            }
        } else {
            std::println("Aborted.");
            return 0;
        }
    }

    std::println("Processing {} files.", conversion_jobs.size());
    std::fflush(stdout);

    QMutex console_mutex;

    auto process_file = [&](const ConversionJob &job) {
        const QFileInfo &file_info = job.input;
        QElapsedTimer timer;
        timer.start();

        QFile in_file(file_info.absoluteFilePath());
        if (!in_file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QMutexLocker locker(&console_mutex);
            std::println(stderr, "Skipping: Cannot open {}", file_info.fileName().toStdString());
            return;
        }

        QTextStream in(&in_file);
        in.setEncoding(QStringConverter::Utf8);
        const QString content = in.readAll();
        in_file.close();

        const QString result = QString::fromStdU16String(convert_plain(normalize_text(content.toStdU16String())));
        const QString &out_name = job.out_name;
        const QString out_path = out_dir.filePath(out_name);

        QFile out_file(out_path);
        if (!out_file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QMutexLocker locker(&console_mutex);
            std::println(stderr, "Skipping: Cannot write to {}", out_name.toStdString());
            return;
        }

        QTextStream out(&out_file);
        out.setEncoding(QStringConverter::Utf8);
        out << result;
        out_file.close();

        QMutexLocker locker(&console_mutex);
        std::println("Converted {} -> {}: {:.3f}s.",
                     file_info.absoluteFilePath().toStdString(),
                     out_path.toStdString(),
                     static_cast<double>(timer.elapsed()) / 1000.0);
        std::fflush(stdout);
    };

    QtConcurrent::blockingMap(conversion_jobs, process_file);

    return 0;
}
