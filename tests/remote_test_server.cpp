// Headless remote API server for client tests (python/fvoyager/tests):
// a TargetStore behind a RemoteServer, no GUI.
//
//   fvoyager-test-server [--name NAME] [--runtime-dir DIR]
//
// Prints the connection file path on the first line of stdout once ready,
// then serves until stdin is closed (so a test harness stops it portably by
// closing the pipe).

#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <cstring>
#include <exception>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    using namespace fv::remote;
    ServerOptions options;
    options.serverName = "FVoyager test server";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--name" && i + 1 < argc) {
            options.name = argv[++i];
        } else if (arg == "--runtime-dir" && i + 1 < argc) {
            options.runtimeDir = argv[++i];
        } else {
            std::cerr << "usage: " << argv[0] << " [--name NAME] [--runtime-dir DIR]\n";
            return 2;
        }
    }

    try {
        TargetStore store;
        // No dispatcher: requests run on the server thread, the only thread
        // touching the store.
        RemoteServer server(store, {}, options);
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
        store.setRegionsListener([&](const std::string& t) { server.notifyRegions(t); });

        std::cout << server.connectionFilePath().string() << std::endl;
        std::string line;
        while (std::getline(std::cin, line)) {
        }
    } catch (const std::exception& e) {
        std::cerr << "fvoyager-test-server: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
