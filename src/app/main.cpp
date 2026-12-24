#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/plugin/PluginManager.h"

#include <QApplication>
#include <QIcon>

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
    // The installed desktop entry's name (FV_APP_ID.desktop), so Wayland
    // compositors and the desktop portal find the menu entry and icon.
    QGuiApplication::setDesktopFileName(QStringLiteral(FV_APP_ID));
    {
        QIcon icon;
        for (const int size : {16, 32, 48, 64, 128, 256}) {
            icon.addFile(QStringLiteral(":/icons/fvoyager-%1.png").arg(size), QSize(size, size));
        }
        QApplication::setWindowIcon(icon);
    }

    // fvoyager [--name NAME] [--no-remote] [--list-plugins] [file.fits]  (Qt options are
    // already removed from arguments()).
    const QStringList args = QApplication::arguments();
    QString viewerName;
    bool noRemote = false;
    bool listPlugins = false;
    QString file;
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == QLatin1String("--name") && i + 1 < args.size()) {
            viewerName = args.at(++i);
        } else if (arg == QLatin1String("--no-remote")) {
            noRemote = true;
        } else if (arg == QLatin1String("--list-plugins")) {
            listPlugins = true;
        } else if (file.isEmpty() && !arg.startsWith(QLatin1String("--"))) {
            file = arg;
        }
    }

    fv::app::MainWindow window;
    if (listPlugins) {   // loads them (needs a display; QT_QPA_PLATFORM=offscreen works)
        int failed = 0;
        for (const fv::ui::PluginInfo& p : window.plugins()) {
            std::cout << (p.loaded ? "loaded " : "FAILED ") << p.id.toStdString() << " " << p.version.toStdString()
                      << "  " << p.path.toStdString();
            if (!p.loaded) std::cout << ": " << p.error.toStdString();
            std::cout << "\n";
            failed += p.loaded ? 0 : 1;
        }
        if (window.plugins().empty()) std::cout << "no plugins found\n";
        return failed ? 1 : 0;
    }
    window.startRemote(viewerName, noRemote);
    window.show();
    if (!file.isEmpty()) window.openFile(file);

    return QApplication::exec();
}
