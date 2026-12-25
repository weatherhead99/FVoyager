// fvoyager-server: the headless server (docs/DESIGN.md §8, Headless
// server). Runs on the host where the data is, without a display: scripts
// there show arrays into it (fv.connect() finds it like a viewer), and
// viewers connect to it over SSH (File ▸ Connect to Server…) to browse its
// targets and the files under its roots, pulling tiles as they view them.
//
//   fvoyager-server [--name NAME] [--root DIR]... [--runtime-dir DIR] ...
//   fvoyager-server --version | --self-test
//
// Every option is also a key of server.toml and an environment variable
// (docs/DESIGN.md §10, Configuration; fvoyager-server --help lists them).
// Prints the connection file's path once ready and serves until SIGINT or
// SIGTERM (so it runs under nohup, tmux or systemd --user).

#include "fv/core/io/FileCache.h"
#include "fv/core/BuildInfo.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/Config.h"
#include "fv/core/ConfigCli.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t stopRequested = 0;

extern "C" void onSignal(int) { stopRequested = 1; }

std::filesystem::path homeDirectory() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home && *home ? std::filesystem::path(home) : std::filesystem::current_path();
}

fv::config::Schema serverSchema() {
    using fv::config::Key;
    using fv::config::Type;
    using fv::config::Value;
    fv::config::Schema s{"fvoyager-server", "server.toml", "FVOYAGER_SERVER_", {}};
    s.keys = {
        Key{"name", Type::String, Value(std::string()),
            "the name viewers and fv.connect(name=...) see (empty: the first free one)", {}, {}, {}},
        Key{"roots", Type::StringList, Value(std::vector<std::string>{}),
            "directories whose files viewers may open (empty: your home directory)", {}, {}, {}},
        Key{"runtime_dir", Type::String, Value(std::string()),
            "where to publish the connection file (empty: $FVOYAGER_RUNTIME_DIR or the platform's own)", {}, {}, {}},
        Key{"files.open", Type::Int, Value(std::int64_t(16)), "files kept open for the next read", {}, 1, 1000},
        Key{"files.memory_mb", Type::Int, Value(std::int64_t(1024)),
            "what open files may hold decompressed (gzipped FITS), in MB", {}, 0, {}},
    };
    return s;
}

} // namespace

int main(int argc, char** argv) {
    using namespace fv::remote;
    fv::config::Config config(serverSchema());
    CLI::App app{"Serves targets shown by scripts on this host, and the FITS, HDF5, MAT, .npy and Archon .raw "
                 "files under the roots, to viewers connecting over SSH (File > Connect to Server...). Stop it "
                 "with Ctrl+C or SIGTERM.",
                 "fvoyager-server"};
    bool showVersion = false, selfTest = false;
    app.add_flag("--version", showVersion, "print the versions of the server and its libraries, and exit");
    app.add_flag("--self-test", selfTest, "exercise each library once in memory, and exit");
    fv::config::CliOptions cli;
    fv::config::addKeyOption(app, cli, "--name", "name", "the name viewers and fv.connect(name=...) see", "NAME");
    std::vector<std::string> roots;
    CLI::Option* rootOption =
        app.add_option("--root", roots, "a directory whose files viewers may open; repeat for several (key roots)")
            ->type_name("DIR")
            ->allow_extra_args(false);
    fv::config::addKeyOption(app, cli, "--runtime-dir", "runtime_dir", "where to publish the connection file", "DIR");
    fv::config::addKeyOption(app, cli, "--open-files", "files.open", "files kept open for the next read", "N");
    fv::config::addKeyOption(app, cli, "--open-files-memory", "files.memory_mb",
                             "what they may hold decompressed, gzipped FITS, in MB", "MB");
    fv::config::addConfigOptions(app, cli, config);
    try {
        app.parse(argc, argv);
    } catch (const CLI::ParseError& e) {
        return fv::config::handleParseError(app, e, config);
    }
    if (showVersion) {
        std::cout << "fvoyager-server " << fv::version() << "\n";
        for (const auto& [name, version] : fv::coreComponentVersions())
            std::cout << "  " << name << ": " << version << "\n";
        return 0;
    }
    if (selfTest) {
        // Checks that every library is wired up, e.g. a portable build
        // dropped on another distribution; needs no files, network or
        // configuration.
        const std::string failures = fv::selfTest();
        if (!failures.empty()) {
            std::cerr << "self-test FAILED:\n" << failures;
            return 1;
        }
        std::cout << "self-test passed\n";
        return 0;
    }
    if (!fv::config::loadConfig(config, cli)) return 2;
    if (rootOption->count()) config.setValue("roots", roots, fv::config::Source::CommandLine, "--root");
    if (cli.printConfig) {
        std::cout << config.describe();
        return 0;
    }

    ServerOptions options;
    options.serverName = "FVoyager server " + fv::version();
    options.window = false;
    options.name = config.getString("name");
    options.runtimeDir = config.getString("runtime_dir");
    std::vector<std::filesystem::path> rootPaths;
    for (const std::string& r : config.getStrings("roots")) rootPaths.emplace_back(r);
    if (rootPaths.empty()) rootPaths.push_back(homeDirectory());
    fv::io::FileCache::shared().setLimits(static_cast<std::size_t>(config.getInt("files.open")),
                                          static_cast<std::size_t>(config.getInt("files.memory_mb")) << 20);

    try {
        // Colour maps named by scripts: the presets and this computer's own.
        auto colorMaps = std::make_shared<fv::ColorMapLibrary>(fv::ColorMapLibrary::defaultDirectory());
        for (const auto& problem : colorMaps->problems())
            std::cerr << "fvoyager-server: colour map " << problem.file.string() << " not taken in: " << problem.message << "\n";
        fv::ColorMapLibrary::setShared(std::move(colorMaps));

        TargetStore store;
        store.setFileRoots(rootPaths);
        // No dispatcher: requests run on the server thread, the only one
        // touching the store.
        RemoteServer server(store, {}, options);
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
        store.setRegionsListener([&](const std::string& t) { server.notifyRegions(t); });

        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
        std::cout << server.connectionFilePath().string() << std::endl;
        std::cerr << "fvoyager-server: serving";
        for (const std::filesystem::path& r : store.fileRoots()) std::cerr << " " << r.string();
        std::cerr << "; stop with Ctrl+C" << std::endl;
        while (!stopRequested) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::cerr << "fvoyager-server: stopping" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "fvoyager-server: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
