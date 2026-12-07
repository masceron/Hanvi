#include "app/app.h"
#include "app/appearance.h"
#include "app/dictionary_access.h"
#include "app/update_install.h"
#include "components/loader.h"
#include "components/mainwindow.h"
#include "core/converter.h"
#include "core/dict.h"

#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QTranslator>
#include <string_view>

namespace {
    class InterfaceTranslations {
    public:
        InterfaceTranslations() {
            if (load_appearance().language != InterfaceLanguage::Vietnamese) return;
            if (widgets.load(QStringLiteral(":/i18n/qt_widgets_vi.qm")))
                QCoreApplication::installTranslator(&widgets);
            if (hanvi.load(QStringLiteral(":/i18n/hanvi_vi.qm")))
                QCoreApplication::installTranslator(&hanvi);
        }

    private:
        QTranslator widgets;
        QTranslator hanvi;
    };
}

int main(int argc, char *argv[]) {
    if (argc > 1 && (std::string_view(argv[1]) == "--apply-update" ||
                     std::string_view(argv[1]) == "--recover-update")) {
        QCoreApplication app(argc, argv);
        InterfaceTranslations translations;
        return apply_staged_update();
    }
    QApplication a(argc, argv);
    InterfaceTranslations translations;
    bool recovering = false;
    if (const auto error = recover_update_startup(recovering); !error.isEmpty()) {
        QMessageBox warning(QMessageBox::Warning, QObject::tr("Hanvi Update"), error, QMessageBox::Ok);
        warning.setTextFormat(Qt::PlainText);
        warning.exec();
        return 1;
    }
    if (recovering) return 0;
    init_style(a);

    const QFileInfo dictionary(dict_db_path());
    const auto canonical = dictionary.canonicalFilePath();
    const auto path = canonical.isEmpty() ? dictionary.absoluteFilePath() : canonical;
    DictionaryAccess access(path);
    if (!access.open()) {
        QMessageBox::warning(nullptr, QObject::tr("Hanvi"),
                             QObject::tr(
                                 "Could not lock the dictionary. Check its folder or wait for the other Hanvi instance to finish syncing."));
        return 1;
    }

    if (const QString opencc = QCoreApplication::applicationDirPath() + "/opencc/t2s.json"; QFile::exists(opencc)) {
        init_opencc(opencc.toLocal8Bit().toStdString());
    }

    Loader loading_screen;
    loading_screen.show();

    // Before the window is built: its segmentation toggle shows the setting.
    hanvi::segmentation = load_frequency_segmentation() ? Segmentation::Frequency : Segmentation::Greedy;
    MainWindow w(path, access);

    load_dict(path.toStdString(), [&] {
        QMetaObject::invokeMethod(&w, [&]() {
            loading_screen.close();
            w.load_data();
            w.show();
            w.start_background_services();
            if (const auto error = finish_update_startup(&w); !error.isEmpty()) {
                QMessageBox::warning(&w, QObject::tr("Hanvi Update"), error);
            }
        }, Qt::QueuedConnection);
    });

    const int result = QApplication::exec();
    hanvi::close_db();
    return result;
}
