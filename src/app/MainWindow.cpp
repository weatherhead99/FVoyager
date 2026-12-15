#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/CanvasView.h"

#include <QAction>
#include <QApplication>
#include <QKeySequence>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>

namespace fv::app {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FVoyager"));
    canvas_ = new ui::CanvasView(this);
    setCentralWidget(canvas_);
    createMenus();
    statusBar()->showMessage(tr("Ready"));
    resize(1200, 800);
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    QAction* open = file->addAction(tr("&Open…"));
    open->setShortcut(QKeySequence::Open);
    open->setEnabled(false);   // FITS loading: milestone 2
    file->addSeparator();
    QAction* quit = file->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About FVoyager"), this, &MainWindow::showAbout);
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
}

void MainWindow::showAbout() {
    QString text = tr("<h3>FVoyager %1</h3><p>Image viewer for FITS, HDF5 and live data.</p><table>")
                       .arg(QString::fromStdString(fv::version()));
    for (const auto& [name, version] : ui::allComponentVersions()) {
        text += QStringLiteral("<tr><td>%1</td><td>&nbsp;%2</td></tr>")
                    .arg(QString::fromStdString(name).toHtmlEscaped(),
                         QString::fromStdString(version).toHtmlEscaped());
    }
    text += QStringLiteral("</table>");
    QMessageBox::about(this, tr("About FVoyager"), text);
}

} // namespace fv::app
