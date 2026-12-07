#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QApplication>
#include <QIcon>
#include <QMouseEvent>
#include <QScreen>
#include <QToolButton>
#include <QWindow>
#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#include <windowsx.h>
#include <dwmapi.h>
#endif

QSize HanviTabBar::sizeHint() const {
    if (count() == 0) {
        return {0, 32};
    }

    int total_width = 0;
    for (int i = 0; i < count(); ++i) {
        const int w = tabRect(i).isValid() ? tabRect(i).width() : 0;
        total_width += std::max(w, tabSizeHint(i).width());
    }
    return {total_width + 8, 32};
}

QSize HanviTabBar::minimumSizeHint() const {
    return {60, 32};
}

void HanviTabBar::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::MiddleButton) {
        middle_pressed_tab = tabAt(event->position().toPoint());
        event->accept();
        return;
    }
    QTabBar::mousePressEvent(event);
}

void HanviTabBar::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::MiddleButton) {
        if (const int release_index = tabAt(event->position().toPoint());
            release_index != -1 && release_index == middle_pressed_tab) {
            emit tabCloseRequested(release_index);
        }
        middle_pressed_tab = -1;
        event->accept();
        return;
    }
    QTabBar::mouseReleaseEvent(event);
}

void HanviTabBar::tabInserted(const int index) {
    QTabBar::tabInserted(index);
    updateGeometry();
}

void HanviTabBar::tabRemoved(const int index) {
    QTabBar::tabRemoved(index);
    updateGeometry();
}

void HanviTabBar::tabLayoutChange() {
    QTabBar::tabLayoutChange();
    updateGeometry();
}

void MainWindow::setup_window_chrome() {
#ifdef Q_OS_WIN
    const auto hwnd = reinterpret_cast<HWND>(winId());
    const DWORD style = GetWindowLong(hwnd, GWL_STYLE);
    SetWindowLong(hwnd, GWL_STYLE, WS_THICKFRAME | style | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
    constexpr MARGINS shadow = {.cxLeftWidth = 1, .cxRightWidth = 1, .cyTopHeight = 1, .cyBottomHeight = 1};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
#endif

    setWindowState(Qt::WindowMaximized);

    ui->tab_container->installEventFilter(this);
    qApp->installEventFilter(this);

    QFont tab_font = ui->tab_bar->font();
    tab_font.setFamilies({"Noto Sans", "Noto Sans SC"});
    tab_font.setPointSizeF(9.5);
    tab_font.setWeight(QFont::Normal);
    ui->tab_bar->setFont(tab_font);

    connect(ui->window_min_btn, &QPushButton::clicked, this, &MainWindow::showMinimized);

    connect(ui->window_max_btn, &QPushButton::clicked, this, [this] {
        if (isMaximized()) showNormal();
        else showMaximized();
    });

    connect(ui->window_close_btn, &QPushButton::clicked, this, &MainWindow::close);

#ifdef Q_OS_WIN
    m_powerNotify = RegisterSuspendResumeNotification(
        reinterpret_cast<HANDLE>(winId()),
        DEVICE_NOTIFY_WINDOW_HANDLE
    );
#endif
}

MainWindow::~MainWindow() {
#ifdef Q_OS_WIN
    if (m_powerNotify) {
        UnregisterSuspendResumeNotification(m_powerNotify);
        m_powerNotify = nullptr;
    }
#endif

    qApp->removeEventFilter(this);
    delete ui;
}

void MainWindow::update_max_restore_button() const {
    if (!ui->window_max_btn) return;
    const QString color = theme_colors_for(appearance_.theme).icon_color;
    if (isMaximized()) {
        ui->window_max_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_restore.svg"), color));
        ui->window_max_btn->setToolTip(tr("Restore Down"));
    } else {
        ui->window_max_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_max.svg"), color));
        ui->window_max_btn->setToolTip(tr("Maximize"));
    }
}

void MainWindow::update_chrome_icons() const {
    const QString color = theme_colors_for(appearance_.theme).icon_color;
    const QString hover_color = appearance_.theme == ThemeId::Dark ? QStringLiteral("#ffffff") : color;

    if (ui->hamburger_btn) {
        ui->hamburger_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/hamburger.svg"), color));
    }
    if (ui->add_tab_btn) {
        ui->add_tab_btn->setIcon(themed_svg_icon(
            QStringLiteral(":/resources/add.svg"), color, QStringLiteral(":/resources/add_hover.svg"), hover_color));
    }
    if (ui->window_min_btn) {
        ui->window_min_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_min.svg"), color));
    }
    update_max_restore_button();
    if (ui->window_close_btn) {
        ui->window_close_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_close.svg"), color,
                                                      QStringLiteral(":/resources/window_close_hover.svg"),
                                                      QStringLiteral("#ffffff")));
    }

    if (ui->tab_bar) {
        const QIcon tab_close = themed_svg_icon(QStringLiteral(":/resources/close.svg"), color,
                                                QStringLiteral(":/resources/close_hover.svg"), hover_color);
        for (int i = 0; i < ui->tab_bar->count(); ++i) {
            if (auto *btn = qobject_cast<QToolButton *>(ui->tab_bar->tabButton(i, QTabBar::RightSide))) {
                btn->setIcon(tab_close);
            }
        }
    }
}

void MainWindow::setup_tab_close_button(const int index) {
    auto *close_btn = new QToolButton(ui->tab_bar);
    close_btn->setObjectName("tab_close_btn");
    close_btn->setFixedSize(20, 20);

    const QString color = theme_colors_for(appearance_.theme).icon_color;
    const QString hover_color = appearance_.theme == ThemeId::Dark ? QStringLiteral("#ffffff") : color;
    close_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/close.svg"), color,
                                       QStringLiteral(":/resources/close_hover.svg"), hover_color));
    close_btn->setIconSize(QSize(12, 12));

    close_btn->setCursor(Qt::PointingHandCursor);
    close_btn->setToolTip(tr("Close tab (Ctrl+W)"));

    connect(close_btn, &QToolButton::clicked, this, [this, close_btn] {
        for (int i = 0; i < ui->tab_bar->count(); ++i) {
            if (ui->tab_bar->tabButton(i, QTabBar::RightSide) == close_btn) {
                close_tab(i);
                break;
            }
        }
    });

    ui->tab_bar->setTabButton(index, QTabBar::RightSide, close_btn);
    ui->tab_bar->updateGeometry();
}

#ifdef Q_OS_WIN
void MainWindow::triggerDpiRecovery() {
    QTimer::singleShot(500, this, [this]() {
        const auto hwnd = reinterpret_cast<HWND>(winId());
        if (!hwnd) return;

        const int screenW = GetSystemMetrics(SM_CXSCREEN);
        const int screenH = GetSystemMetrics(SM_CYSCREEN);

        SendNotifyMessageW(HWND_BROADCAST, WM_DISPLAYCHANGE, 32, MAKELPARAM(screenW, screenH));

        if (windowHandle()) {
            if (QScreen *primary = QGuiApplication::primaryScreen(); primary && windowHandle()->screen() != primary) {
                windowHandle()->setScreen(primary);
            }
        }

        const UINT realDpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetWindowRect(hwnd, &rc);
        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(realDpi, realDpi), reinterpret_cast<LPARAM>(&rc));

        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

        const QFont f = QApplication::font();
        QApplication::setFont(f);

        this->updateGeometry();
        this->repaint();
    });
}
#endif

void MainWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::WindowStateChange) {
        update_max_restore_button();
    }
    QMainWindow::changeEvent(event);
}

bool MainWindow::handle_window_chrome_event(QObject *obj, QEvent *event) {
#ifndef Q_OS_WIN
    if (obj == windowHandle() && handle_edge_resize(event)) {
        return true;
    }
#endif

    if (obj == ui->tab_container) {
        if (event->type() == QEvent::MouseButtonPress) {
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const QWidget *child = ui->tab_container->childAt(me->position().toPoint()); !child || child ==
                    ui->tab_container) {
                    if (windowHandle()) {
                        windowHandle()->startSystemMove();
                        return true;
                    }
                }
            }
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const QWidget *child = ui->tab_container->childAt(me->position().toPoint()); !child || child ==
                    ui->tab_container) {
                    if (isMaximized()) {
                        showNormal();
                    } else {
                        showMaximized();
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

#ifndef Q_OS_WIN
Qt::Edges MainWindow::resize_edges_at(const QPointF &pos) const {
    if (isMaximized() || isFullScreen()) return {};

    constexpr int border_width = 8;
    Qt::Edges edges;
    if (pos.x() < border_width) edges |= Qt::LeftEdge;
    if (pos.x() >= width() - border_width) edges |= Qt::RightEdge;
    if (pos.y() < border_width) edges |= Qt::TopEdge;
    if (pos.y() >= height() - border_width) edges |= Qt::BottomEdge;
    return edges;
}

void MainWindow::update_resize_cursor(const Qt::Edges edges) {
    if (edges == resize_cursor_edges) return;

    Qt::CursorShape shape;
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge)) {
        shape = Qt::SizeFDiagCursor;
    } else if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge)) {
        shape = Qt::SizeBDiagCursor;
    } else if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
        shape = Qt::SizeHorCursor;
    } else {
        shape = Qt::SizeVerCursor;
    }

    if (resize_cursor_edges) QGuiApplication::restoreOverrideCursor();
    if (edges) QGuiApplication::setOverrideCursor(shape);
    resize_cursor_edges = edges;
}

bool MainWindow::handle_edge_resize(QEvent *event) {
    switch (event->type()) {
        case QEvent::MouseMove:
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->buttons() == Qt::NoButton) {
                update_resize_cursor(resize_edges_at(me->position()));
            }
            break;
        case QEvent::MouseButtonPress:
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const Qt::Edges edges = resize_edges_at(me->position());
                    edges && windowHandle()->startSystemResize(edges)) {
                    update_resize_cursor({});
                    return true;
                }
            }
            break;
        case QEvent::Leave:
            update_resize_cursor({});
            break;
        default:
            break;
    }
    return false;
}
#endif

#ifdef Q_OS_WIN
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType == "windows_generic_MSG") {
        if (const auto *msg = static_cast<MSG *>(message);
            msg->message == WM_POWERBROADCAST && (
                msg->wParam == PBT_APMRESUMEAUTOMATIC || msg->wParam == PBT_APMRESUMESUSPEND)) {
            triggerDpiRecovery();
        } else if (msg->message == WM_NCCALCSIZE) {
            if (msg->wParam == TRUE) {
                auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
                WINDOWPLACEMENT wp;
                wp.length = sizeof(WINDOWPLACEMENT);
                GetWindowPlacement(msg->hwnd, &wp);

                if (wp.showCmd == SW_SHOWMAXIMIZED) {
                    const int borderX = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    const int borderY = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);

                    params->rgrc[0].left += borderX;
                    params->rgrc[0].top += borderY;
                    params->rgrc[0].right -= borderX;
                    params->rgrc[0].bottom -= borderY;
                }
                *result = 0;
                return true;
            }
        } else if (msg->message == WM_GETMINMAXINFO) {
            auto *mmi = reinterpret_cast<MINMAXINFO *>(msg->lParam);
            const auto hMonitor = MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi;
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfo(hMonitor, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            *result = 0;
            return true;
        } else if (msg->message == WM_NCHITTEST) {
            const POINT pt = {.x = GET_X_LPARAM(msg->lParam), .y = GET_Y_LPARAM(msg->lParam)};
            RECT rc;
            GetWindowRect(reinterpret_cast<HWND>(winId()), &rc);

            if (!isMaximized()) {
                constexpr int border_width = 8;
                const bool left = pt.x >= rc.left && pt.x < rc.left + border_width;
                const bool right = pt.x < rc.right && pt.x >= rc.right - border_width;
                const bool top = pt.y >= rc.top && pt.y < rc.top + border_width;
                const bool bottom = pt.y < rc.bottom && pt.y >= rc.bottom - border_width;

                if (top && left) {
                    *result = HTTOPLEFT;
                    return true;
                }
                if (top && right) {
                    *result = HTTOPRIGHT;
                    return true;
                }
                if (bottom && left) {
                    *result = HTBOTTOMLEFT;
                    return true;
                }
                if (bottom && right) {
                    *result = HTBOTTOMRIGHT;
                    return true;
                }
                if (left) {
                    *result = HTLEFT;
                    return true;
                }
                if (right) {
                    *result = HTRIGHT;
                    return true;
                }
                if (top) {
                    *result = HTTOP;
                    return true;
                }
                if (bottom) {
                    *result = HTBOTTOM;
                    return true;
                }
            }

            POINT client_pt = pt;
            ScreenToClient(reinterpret_cast<HWND>(winId()), &client_pt);
            const qreal dpr = devicePixelRatioF();
            const QPoint local_pos(
                static_cast<int>(std::round(client_pt.x / dpr)),
                static_cast<int>(std::round(client_pt.y / dpr))
            );

            if (ui->tab_container && ui->tab_container->geometry().contains(local_pos)) {
                const QPoint tab_c_pos = ui->tab_container->mapFrom(this, local_pos);
                const QWidget *child = ui->tab_container->childAt(tab_c_pos);

                if (!child || child == ui->tab_container) {
                    *result = HTCAPTION;
                    return true;
                }

                *result = HTCLIENT;
                return true;
            }

            *result = HTCLIENT;
            return true;
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}
#endif
