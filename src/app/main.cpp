#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/plugin/PluginManager.h"

#include <QApplication>
#include <QIcon>

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

void printUsage() {
    std::cout <<
        R"(Usage: fvoyager [options] [file ...]

Opens image files (FITS, HDF5, MATLAB -v7.3, NumPy .npy, Archon .raw). A
file name may pick one entry in brackets, as ds9 takes it: flat.fits[1],
flat.fits[AMPE], run.h5[/entry/data] (quote it in the shell). Several files
open as one target each, the last one shown.

When a viewer is already running, the files open there and this command
exits, unless --new-window is given.

Options:
  --mosaic         open the files given as one mosaic
  --new-window     start a new viewer even if one is running
  --name NAME      the viewer's name for Python (fv.connect("NAME")); with
                   files, hand them to the running viewer of that name
  --no-remote      start without the Python/remote API (implies --new-window)
  --list-plugins   load the plugins, list them and exit
  --version        print the versions of FVoyager and its libraries
  --self-test      check that the libraries work, and exit
  -h, --help       print this help
)";
}

/// The newest running viewer (not a headless fvoyager-server), by name if given.
std::optional<fv::remote::ConnectionInfo> runningViewer(const std::string& name) {
    std::optional<fv::remote::ConnectionInfo> best;
    for (const fv::remote::ConnectionInfo& info : fv::remote::listViewers(fv::remote::defaultRuntimeDirectory())) {
        if (info.server.rfind("FVoyager server", 0) == 0) continue;
        if (!name.empty() && info.name != name) continue;
        if (!best || info.started > best->started) best = info;
    }
    return best;
}

/// Opens `files` in a running viewer. True if it took them; false if there
/// is none (or it does not answer), so a new window should start. Errors
/// about a file are printed and end the program with exit code 1.
bool handToRunningViewer(const std::vector<std::string>& files, const std::string& name, int& exitCode) {
    const std::optional<fv::remote::ConnectionInfo> info = runningViewer(name);
    if (!info) return false;
    using fv::remote::RemoteError;
    try {
        fv::remote::RemoteClient client(*info, std::chrono::milliseconds(3000));
        client.hello();   // still alive? (a stale connection file times out here)
        for (const std::string& f : files) {
            const fv::io::EntrySpec spec = fv::io::parseEntrySpec(f);
            fv::remote::OpenFileCommand command;
            std::error_code ec;
            const std::filesystem::path absolute = std::filesystem::absolute(spec.path, ec);
            command.path = ec ? spec.path : absolute.string();
            command.hdu = spec.hdu;
            command.hduName = spec.name;
            try {
                const fv::remote::TargetSummary t = client.openFile(command);
                std::cout << "opened " << f << " as " << t.name << " in the running viewer " << info->name << "\n";
            } catch (const RemoteError& e) {
                if (e.code() == RemoteError::Code::Internal) throw;
                std::cerr << "fvoyager: " << e.what() << "\n";
                exitCode = 1;
            }
        }
        return true;
    } catch (const RemoteError&) {
        return false;   // no answer: start a window of our own
    }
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
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        }
    }
    // Files for a viewer that is already running: handed over without
    // starting Qt (and so without a display).
    {
        std::vector<std::string> files;
        std::string name;
        bool newWindow = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--name" && i + 1 < argc) name = argv[++i];
            else if (arg == "--new-window" || arg == "--no-remote" || arg == "--mosaic" || arg == "--list-plugins")
                newWindow = true;   // a mosaic of several files needs this window's own loading
            else if (!arg.starts_with("-")) files.emplace_back(arg);
        }
        int exitCode = 0;
        if (!files.empty() && !newWindow && handToRunningViewer(files, name, exitCode)) return exitCode;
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

    // Qt's own options are already removed from arguments().
    const QStringList args = QApplication::arguments();
    QString viewerName;
    bool noRemote = false;
    bool listPlugins = false;
    bool mosaic = false;
    QStringList files;
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == QLatin1String("--name") && i + 1 < args.size()) {
            viewerName = args.at(++i);
        } else if (arg == QLatin1String("--no-remote")) {
            noRemote = true;
        } else if (arg == QLatin1String("--list-plugins")) {
            listPlugins = true;
        } else if (arg == QLatin1String("--mosaic")) {
            mosaic = true;
        } else if (arg == QLatin1String("--new-window")) {
            // handled above
        } else if (arg.startsWith(QLatin1Char('-'))) {
            std::cerr << "fvoyager: unknown option " << arg.toStdString() << " (see --help)\n";
            return 2;
        } else {
            files << arg;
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
    if (mosaic && !files.isEmpty()) {
        window.openFiles(files, /*asMosaic=*/true, /*replace=*/true);
    } else {
        for (const QString& f : files) window.openFile(f, /*asMosaic=*/false, /*replace=*/false);
    }

    return QApplication::exec();
}
