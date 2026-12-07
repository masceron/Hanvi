#pragma once

#include <QTabBar>

class HanviTabBar : public QTabBar {
public:
    explicit HanviTabBar(QWidget *parent = nullptr) : QTabBar(parent) {
    }

    [[nodiscard]] QSize sizeHint() const override;

    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void tabInserted(int index) override;

    void tabRemoved(int index) override;

    void tabLayoutChange() override;

private:
    int middle_pressed_tab = -1;
};
