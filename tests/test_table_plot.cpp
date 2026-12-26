// Columns of the Table panel as series for the Plot panel, and the dialog
// that picks them. Offscreen.

#include "testing.h"

#include "Table.h"

#include "fv/core/io/ImageFile.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QApplication>
#include <QComboBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <fitsio.h>

#include <cmath>
#include <optional>

using namespace fv;
using namespace fv::plugins::table;

namespace {

std::string writeTable(const QString& dir) {
    const std::string path = dir.toStdString() + "/ptc.fits";
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, path.c_str(), &status);
    const char* names[] = {"NAME", "MEAN", "VAR", "DMEAN", "DVAR", "VEC"};
    const char* forms[] = {"4A", "1D", "1D", "1E", "1E", "2D"};
    const char* units[] = {"", "ADU", "ADU2", "ADU", "ADU2", ""};
    fits_create_tbl(f, BINARY_TBL, 3, 6, const_cast<char**>(names), const_cast<char**>(forms), const_cast<char**>(units),
                    "PTC", &status);
    double mean[] = {500, 100, 9000}, var[] = {250, std::nan(""), 4000}, vec[6] = {};
    float dmean[] = {1, 2, 3}, dvar[] = {4, 5, 6};
    fits_write_col(f, TDOUBLE, 2, 1, 1, 3, mean, &status);
    fits_write_col(f, TDOUBLE, 3, 1, 1, 3, var, &status);
    fits_write_col(f, TFLOAT, 4, 1, 1, 3, dmean, &status);
    fits_write_col(f, TFLOAT, 5, 1, 1, 3, dvar, &status);
    fits_write_col(f, TDOUBLE, 6, 1, 1, 6, vec, &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("columns as series", [] {
        QTemporaryDir dir;
        const auto file = io::openImageFile(writeTable(dir.path()));
        ui::ImageView view;
        ui::PluginHost::Backend backend;
        backend.file = [&] { return file.get(); };
        ui::PluginHost host(&view, backend);
        Panel panel(host);
        FV_CHECK_THROWS(panel.columnSeries({}), std::invalid_argument);
        FV_CHECK(panel.showEntry(1));

        Series s = panel.columnSeries({2, 1, 4, 3});
        s.check();
        FV_CHECK(s.title == "ptc.fits[1] PTC: VAR against MEAN" && s.x.label() == "MEAN [ADU]" && s.y.label() == "VAR [ADU2]");
        FV_CHECK(s.size() == 3 && s.at(0) == 500 && s.at(1) == 100 && s.values[2] == 4000 && std::isnan(s.values[1]));
        FV_CHECK(s.error[1] == 5 && s.xError[2] == 3 && !s.equalStep());

        s = panel.columnSeries({1, {}, {}, 3});   // rows have no error
        s.check();
        FV_CHECK(s.title == "ptc.fits[1] PTC: MEAN" && s.x.label() == "row" && s.at(0) == 1 && s.equalStep() == 1.0 && s.xError.empty());

        // The dialog, from the panel's button.
        std::optional<Series> sent;
        QObject::connect(&host, &ui::PluginHost::plotRequested, [&](const Series& p) { sent = p; });
        QTimer::singleShot(0, [] {
            auto* dialog = qobject_cast<PlotDialog*>(QApplication::activeModalWidget());
            FV_CHECK(dialog != nullptr);
            if (!dialog) return;
            const auto boxes = dialog->findChildren<QComboBox*>();
            FV_CHECK(boxes.size() == 4 && boxes[0]->count() == 4);   // not NAME or VEC
            FV_CHECK(boxes[0]->currentText() == "MEAN [ADU]" && !boxes[3]->isEnabled());
            boxes[0]->setCurrentIndex(boxes[0]->findText("VAR [ADU2]"));
            boxes[2]->setCurrentIndex(boxes[2]->findText("MEAN [ADU]"));
            FV_CHECK(boxes[3]->isEnabled());
            dialog->accept();
        });
        for (auto* b : panel.findChildren<QToolButton*>())
            if (b->text() == QStringLiteral("Plot…")) b->click();
        FV_CHECK(sent && sent->title == "ptc.fits[1] PTC: VAR against MEAN" && sent->error.empty());
    });

    return fv::test::report();
}
