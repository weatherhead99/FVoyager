// fvoyager-server: the headless server (docs/DESIGN.md §8, Headless
// server). Runs on the host where the data is, without a display: scripts
// there show arrays into it (fv.connect() finds it like a viewer), and
// viewers connect to it over SSH (File ▸ Connect to Server…) to browse its
// targets and the files under its roots, pulling tiles as they view them.
//
//   fvoyager-server [--name NAME] [--root DIR]... [--runtime-dir DIR]
//   fvoyager-server --version | --self-test
//
// Prints the connection file's path once ready and serves until SIGINT or
// SIGTERM (so it runs under nohup, tmux or systemd --user).

#include "fv/core/BuildInfo.h"
#include "fv/core/ColorMapLibrary.h"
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

void usage(std::ostream& out, const char* argv0) {
    out << "usage: " << argv0 << " [--name NAME] [--root DIR]... [--runtime-dir DIR]\n"
        << "\n"
        << "Serves targets shown by scripts on this host, and the FITS, HDF5, MAT, .npy\n"
        << "and Archon .raw files under the roots (default: your home directory), to viewers\n"
        << "connecting over SSH (File > Connect to Server...). Stop it with Ctrl+C or\n"
        << "SIGTERM.\n"
        << "\n"
        << "  --name NAME         the name viewers and fv.connect(name=...) see\n"
        << "                      (default: the first free one)\n"
        << "  --root DIR          a directory whose files viewers may open; repeat\n"
        << "                      for several\n"
        << "  --runtime-dir DIR   where to publish the connection file\n"
        << "  --version           print the versions of the server and its libraries\n"
        << "  --self-test         exercise each library once in memory, and exit\n";
}

std::filesystem::path homeDirectory() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home && *home ? std::filesystem::path(home) : std::filesystem::current_path();
}

} // namespace

int main(int argc, char** argv) {
    using namespace fv::remote;
    ServerOptions options;
    options.serverName = "FVoyager server " + fv::version();
    std::vector<std::filesystem::path> roots;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--name" && i + 1 < argc) {
            options.name = argv[++i];
        } else if (arg == "--root" && i + 1 < argc) {
            roots.emplace_back(argv[++i]);
        } else if (arg == "--runtime-dir" && i + 1 < argc) {
            options.runtimeDir = argv[++i];
        } else if (arg == "--version") {
            std::cout << "fvoyager-server " << fv::version() << "\n";
            for (const auto& [name, version] : fv::coreComponentVersions())
                std::cout << "  " << name << ": " << version << "\n";
            return 0;
        } else if (arg == "--self-test") {
            // Checks that every library is wired up, e.g. a portable build
            // dropped on another distribution; needs no files or network.
            const std::string failures = fv::selfTest();
            if (!failures.empty()) {
                std::cerr << "self-test FAILED:\n" << failures;
                return 1;
            }
            std::cout << "self-test passed\n";
            return 0;
        } else if (arg == "--help" || arg == "-h") {
            usage(std::cout, argv[0]);
            return 0;
        } else {
            usage(std::cerr, argv[0]);
            return 2;
        }
    }
    if (roots.empty()) roots.push_back(homeDirectory());

    try {
        // Colour maps named by scripts: the presets and this computer's own.
        auto colorMaps = std::make_shared<fv::ColorMapLibrary>(fv::ColorMapLibrary::defaultDirectory());
        for (const auto& problem : colorMaps->problems())
            std::cerr << "fvoyager-server: colour map " << problem.file.string() << " not taken in: " << problem.message << "\n";
        fv::ColorMapLibrary::setShared(std::move(colorMaps));

        TargetStore store;
        store.setFileRoots(roots);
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
