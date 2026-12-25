#include "AppConfig.h"
#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/core/Config.h"
#include "fv/core/ConfigCli.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/plugin/PluginManager.h"

#include <QApplication>
#include <QIcon>
#include <QMessageBox>
#include <QTimer>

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

const char* const kDescription =
    R"(Opens image files (FITS, HDF5, MATLAB -v7.3, NumPy .npy, Archon .raw). A
file name may pick one entry in brackets, as ds9 takes it: flat.fits[1],
flat.fits[AMPE], run.h5[/entry/data] (quote it in the shell). Several files
open as one target each, the last one shown.

When a viewer is already running, the files open there and this command
exits, unless --new-window is given. Qt's own options (-platform, -style...)
are passed on to Qt.)";

/// Qt's own command-line options, with and without a value: kept apart from
/// ours and given to QApplication.
bool isQtOption(std::string_view arg, bool& takesValue) {
    static const std::string_view withValue[] = {"platform", "platformpluginpath", "platformtheme", "plugin",
                                                 "qwindowgeometry", "qwindowicon", "qwindowtitle", "session",
                                                 "style", "stylesheet", "display", "geometry", "qmljsdebugger"};
    static const std::string_view flags[] = {"reverse", "nograb", "dograb", "widgetcount", "sync"};
    if (arg.size() < 2 || arg[0] != '-') return false;
    std::string_view name = arg.substr(arg[1] == '-' ? 2 : 1);
    const std::size_t eq = name.find('=');
    const bool inline_ = eq != std::string_view::npos;
    if (inline_) name = name.substr(0, eq);
    for (std::string_view w : withValue)
        if (name == w) {
            takesValue = !inline_;
            return true;
        }
    for (std::string_view f : flags)
        if (name == f) {
            takesValue = false;
            return true;
        }
    return false;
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

/// Hands `files` to a running viewer, which answers before it loads them.
/// True if it took them; false if there is none (or it does not answer), so a
/// new window should start. Files that do not exist are reported here, with
/// exit code 1; the viewer's window shows any other problem.
bool handToRunningViewer(const std::vector<std::string>& files, const std::string& name, int& exitCode) {
    const std::optional<fv::remote::ConnectionInfo> info = runningViewer(name);
    if (!info) return false;
    std::vector<std::string> given, absolute, problems;
    for (const std::string& f : files) {
        const fv::io::EntrySpec spec = fv::io::parseEntrySpec(f);
        std::error_code ec;
        const std::filesystem::path path = std::filesystem::absolute(spec.path, ec);
        if (ec || !std::filesystem::exists(path, ec)) {
            problems.push_back("no such file: " + spec.path);
        } else if (!std::filesystem::is_regular_file(path, ec)) {
            problems.push_back("not a file: " + spec.path);
        } else {
            given.push_back(f);
            absolute.push_back(path.string() + f.substr(spec.path.size()));   // with its [entry]
        }
    }
    try {
        // Answered by the viewer's network thread, even while its window is
        // busy: no answer in this time means it is gone (a stale connection
        // file) or hung.
        fv::remote::RemoteClient(*info, std::chrono::milliseconds(3000)).openInWindow(absolute);
    } catch (const fv::remote::RemoteError&) {
        return false;   // start a window of our own
    }
    for (const std::string& f : given)
        std::cout << "opening " << f << " in the running viewer " << info->name << "\n";
    for (const std::string& p : problems) std::cerr << "fvoyager: " << p << "\n";
    if (!problems.empty()) exitCode = 1;
    return true;
}

} // namespace

int main(int argc, char* argv[]) {
    // Qt's options go to QApplication, the rest to CLI11.
    std::vector<char*> qtArgs{argv[0]};
    std::vector<std::string> ours;
    for (int i = 1; i < argc; ++i) {
        bool takesValue = false;
        if (isQtOption(argv[i], takesValue)) {
            qtArgs.push_back(argv[i]);
            if (takesValue && i + 1 < argc) qtArgs.push_back(argv[++i]);
        } else {
            ours.emplace_back(argv[i]);
        }
    }

    fv::config::Config& config = fv::app::appConfig();
    CLI::App cli{kDescription, "fvoyager"};
    fv::config::CliOptions options;
    std::vector<std::string> files;
    bool mosaic = false, newWindow = false, noRemote = false, listPlugins = false, versions = false, selfTest = false;
    cli.add_option("files", files, "image files to open")->type_name("FILE");
    cli.add_flag("--mosaic", mosaic, "open the files given as one mosaic");
    cli.add_flag("--new-window", newWindow, "start a new viewer even if one is running");
    fv::config::addKeyOption(cli, options, "--name", "remote.name",
                             "the viewer's name for Python (fv.connect(\"NAME\")); with files, hand them to the "
                             "running viewer of that name",
                             "NAME");
    cli.add_flag("--no-remote", noRemote, "start without the Python/remote API (implies --new-window)");
    cli.add_flag("--list-plugins", listPlugins, "load the plugins, list them and exit");
    cli.add_flag("--version", versions, "print the versions of FVoyager and its libraries");
    cli.add_flag("--self-test", selfTest, "check that the libraries work, and exit");
    fv::config::addConfigOptions(cli, options, config);
    try {
        // CLI11 wants them last first.
        std::vector<std::string> reversed(ours.rbegin(), ours.rend());
        cli.parse(reversed);
    } catch (const CLI::ParseError& e) {
        return fv::config::handleParseError(cli, e, config);
    }
    // Handled before QApplication so they work without a display.
    if (versions) {
        printVersions();
        return 0;
    }
    if (selfTest) return runSelfTest();
    if (!fv::config::loadConfig(config, options)) return 2;
    if (options.printConfig) {
        std::cout << config.describe();
        return 0;
    }
    const std::string viewerName = config.getString("remote.name");
    // Files for a viewer that is already running: handed over without
    // starting Qt (and so without a display). A mosaic of several files
    // needs this window's own loading.
    if (!files.empty() && !newWindow && !noRemote && !mosaic && !listPlugins) {
        int exitCode = 0;
        if (handToRunningViewer(files, viewerName, exitCode)) return exitCode;
    }

    int qtArgc = static_cast<int>(qtArgs.size());
    qtArgs.push_back(nullptr);
    QApplication app(qtArgc, qtArgs.data());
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

    // Preferences of earlier versions, kept in QSettings, move to fvoyager.toml.
    const QString migrationError = fv::app::migrateOldSettings();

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
    window.startRemote(QString::fromStdString(viewerName), noRemote);
    window.show();
    QStringList paths;
    for (const std::string& f : files) paths << QString::fromStdString(f);
    if (mosaic && !paths.isEmpty()) {
        window.openFiles(paths, /*asMosaic=*/true, /*replace=*/true);
    } else {
        for (const QString& f : paths) window.openFile(f, /*asMosaic=*/false, /*replace=*/false);
    }
    // Problems in the configuration files or variables: printed already, and
    // shown once the window is up.
    QStringList problems;
    for (const fv::config::Problem& p : config.problems()) {
        QString where = p.origin.file.empty() ? QString() : QString::fromStdString(p.origin.file.string()) + ": ";
        problems << where + QString::fromStdString(p.message);
    }
    if (!migrationError.isEmpty())
        problems << QApplication::translate("main", "Earlier settings not moved to %1: %2")
                        .arg(QString::fromStdString(config.userFile().string()), migrationError);
    if (!problems.isEmpty())
        QTimer::singleShot(0, &window, [&window, problems] {
            QMessageBox::warning(&window, QApplication::translate("main", "Configuration"),
                                 QApplication::translate("main", "Some settings were ignored:\n\n%1")
                                     .arg(problems.join(QLatin1Char('\n'))));
        });

    return QApplication::exec();
}
