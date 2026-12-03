#include "app/app.h"
#include "app/appearance.h"
#include "app/update_install.h"
#include "components/loader.h"
#include "components/mainwindow.h"
#include "core/converter.h"
#include "core/dict.h"

#include <QFile>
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
    if (argc > 1 && std::string_view(argv[1]) == "--apply-update") {
        QCoreApplication app(argc, argv);
        InterfaceTranslations translations;
        return apply_staged_update();
    }
    QApplication a(argc, argv);
    InterfaceTranslations translations;
    init_style(a);

    if (const QString opencc = QCoreApplication::applicationDirPath() + "/opencc/t2s.json"; QFile::exists(opencc)) {
        init_opencc(opencc.toLocal8Bit().toStdString());
    }

    Loader loading_screen;
    loading_screen.show();

    // Before the window is built: its segmentation toggle shows the setting.
    hanvi::segmentation = load_frequency_segmentation() ? Segmentation::Frequency : Segmentation::Greedy;
    MainWindow w;

    load_dict(dict_db_path().toStdString(), [&] {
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

    return QApplication::exec();
}
