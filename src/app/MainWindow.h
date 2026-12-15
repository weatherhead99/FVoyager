#pragma once

#include <QMainWindow>

namespace fv::ui {
class CanvasView;
}

namespace fv::app {

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

private:
    void createMenus();
    void showAbout();

    ui::CanvasView* canvas_ = nullptr;
};

} // namespace fv::app
