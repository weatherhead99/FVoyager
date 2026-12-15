#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/ui/BuildInfo.h"

#include <QApplication>

#include <iostream>
#include <string_view>

namespace {

void printVersions() {
    std::cout << "FVoyager " << fv::version() << "\n";
    for (const auto& [name, version] : fv::ui::allComponentVersions()) {
        std::cout << "  " << name << ": " << version << "\n";
    }
}

int runSelfTest() {
    const std::string failures = fv::selfTest();
    if (!failures.empty()) {
        std::cerr << "self-test FAILED:\n" << failures;
        return 1;
    }
    std::cout << "self-test passed\n";
    return 0;
}

} // namespace

int main(int argc, char* argv[]) {
    // Handled before QApplication so they work without a display.
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--version") {
            printVersions();
            return 0;
        }
        if (arg == "--self-test") {
            return runSelfTest();
        }
    }

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FVoyager"));
    QApplication::setOrganizationName(QStringLiteral("FVoyager"));   // QSettings location
    QApplication::setApplicationVersion(QString::fromStdString(fv::version()));

    fv::app::MainWindow window;
    window.show();

    // fvoyager [file.fits]: open the first file argument (Qt options are
    // already removed from arguments()).
    const QStringList args = QApplication::arguments();
    if (args.size() > 1) window.openFile(args.at(1));

    return QApplication::exec();
}
