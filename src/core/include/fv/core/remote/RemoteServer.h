#pragma once
// ZeroMQ server of the remote API (docs/DESIGN.md §8). A background thread
// owns the sockets (command ROUTER, data PULL, event PUB), checks the auth
// key and decodes arrays; RemoteApi calls run on the host thread through the
// Dispatcher. The UI never waits for the network.

#include "fv/core/export.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fv::remote {

struct ServerOptions {
    std::string name;                ///< viewer name; empty = first free default
    std::string bindHost = "127.0.0.1";
    int commandPort = 0;             ///< 0 = ephemeral
    int dataPort = 0;
    int eventPort = 0;
    std::string key;                 ///< empty = random
    std::filesystem::path runtimeDir;   ///< empty = defaultRuntimeDirectory()
    bool publishConnectionFile = true;
    std::string serverName;          ///< e.g. "FVoyager 0.1.0"
    /// It shows images; false for a headless server, which clients then
    /// choose only by name or when no viewer runs.
    bool window = true;
    /// Opens files in the window (open_in_window), on the host thread after
    /// the reply has gone; must not throw. Empty: the request is Unsupported.
    std::function<void(const std::vector<std::string>& files)> openInWindow;
};

/// Runs a task on the host thread (e.g. a queued call to the Qt main
/// thread). Empty: tasks run on the server thread itself (headless use).
using Dispatcher = std::function<void(std::function<void()>)>;

class FV_CORE_EXPORT RemoteServer {
public:
    /// Binds the sockets, publishes the connection file and starts the
    /// thread; throws std::runtime_error on failure. Only loopback hosts can
    /// be bound until CURVE encryption is implemented.
    RemoteServer(RemoteApi& api, Dispatcher dispatcher, ServerOptions options = {});
    /// Stops the thread and removes the connection file. Destroy on the host
    /// thread, before the RemoteApi: tasks still queued there are skipped.
    ~RemoteServer();

    RemoteServer(const RemoteServer&) = delete;
    RemoteServer& operator=(const RemoteServer&) = delete;

    const ConnectionInfo& connection() const;
    /// Path of the published connection file (empty if not published).
    std::filesystem::path connectionFilePath() const;

    /// Publish events to subscribers; callable from any thread.
    /// `view`: for Displayed, the window's view that shows it now.
    void notifyTarget(const std::string& target, TargetEvent event, const std::string& view = {});
    void notifyRegions(const std::string& target);

    struct Stats {
        std::uint64_t requests = 0;   ///< command requests answered
        std::uint64_t shows = 0;      ///< data-socket frames applied
        std::uint64_t dropped = 0;    ///< data-socket frames superseded (latest wins)
        std::uint64_t rejected = 0;   ///< bad key or malformed
    };
    Stats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::remote
