#pragma once
// A connection to a server whose data the window pulls (docs/DESIGN.md §8,
// Headless server): fvoyager-server, or any viewer, on this computer or on
// another host through an SSH tunnel. Lists the server's targets, builds
// frames whose layers fetch tiles from it, and reports its events.

#include "fv/core/Frame.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <QObject>
#include <QString>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QProcess;
class QTimer;

namespace fv::remote {
class RemoteClient;
class TileFetcher;
class RemoteQueries;
} // namespace fv::remote

namespace fv::app {

class ServerConnection;

/// A listing or connection in progress (ServerConnection::list / open).
/// The window stays responsive meanwhile. Deleting the job cancels it (and
/// stops its ssh); otherwise its callback runs once, on the GUI thread, and
/// the job then deletes itself.
class ServerJob : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
};

class ServerConnection : public QObject {
    Q_OBJECT

public:
    using ListDone = std::function<void(std::optional<std::vector<remote::ConnectionInfo>> servers, QString error)>;
    using OpenDone = std::function<void(std::unique_ptr<ServerConnection> connection, QString error)>;

    /// Finds the servers running on `host` (an SSH destination: a name from
    /// ~/.ssh/config or user@host; empty: this computer, without SSH), most
    /// recently started first, not counting this process; nullopt and an
    /// error on failure (ssh gets up to 30 s). `parent` owns the job.
    static ServerJob* list(const QString& host, QObject* parent, ListDone done);

    /// Connects to a server `list` found: on another host, through a new
    /// SSH tunnel forwarding its command and event ports. Done once the
    /// server answers (up to ~15 s); null and an error on failure. The
    /// connection has no parent.
    static ServerJob* open(const QString& host, const remote::ConnectionInfo& info, QObject* parent, OpenDone done);

    ~ServerConnection() override;

    /// "host:name" ("local:name" on this computer); prefixes mirrored targets.
    QString label() const;
    QString host() const { return host_; }
    const remote::ConnectionInfo& info() const { return info_; }
    /// Through the tunnel: 127.0.0.1 and the local ends of the forwards.
    const remote::ConnectionInfo& localInfo() const { return local_; }

    /// The server's targets. Throws remote::RemoteError.
    std::vector<remote::TargetSummary> targets();
    /// A frame of `target` whose layers pull tiles from the server.
    /// Throws remote::RemoteError.
    fv::Frame frame(const std::string& target);

    /// Runs `work` on a worker thread with a connection of its own (with
    /// `timeout`), then what it returns on `context`'s thread, unless
    /// `context` is gone by then. `work` catches its own exceptions.
    using Work = std::function<std::function<void()>(remote::RemoteClient& client)>;
    void inBackground(QObject* context, std::chrono::milliseconds timeout, Work work) const;

signals:
    /// A target on the server was added, updated, removed or displayed.
    void targetEvent(const QString& target, remote::TargetEvent event);
    /// The tunnel closed (ssh exited); the connection is unusable.
    void lost(const QString& why);
    /// Tile requests started failing (`error`), or work again (empty).
    void healthChanged(const QString& error);

private:
    friend class OpenJob;
    ServerConnection(QString host, remote::ConnectionInfo info, remote::ConnectionInfo local, QObject* parent);
    /// Takes over the tunnel's ssh: reports `lost` when it exits.
    void adoptTunnel(QProcess* ssh);
    void pollEvents();

    QString host_;
    remote::ConnectionInfo info_;
    remote::ConnectionInfo local_;
    QProcess* ssh_ = nullptr;
    std::unique_ptr<remote::RemoteClient> client_;   // GUI thread: targets, geometry, events
    std::shared_ptr<remote::TileFetcher> fetcher_;   // its own thread and connection
    std::shared_ptr<remote::RemoteQueries> queries_;   // analyses (histograms, profiles...): another connection
    QTimer* poll_ = nullptr;
    QString lastError_;
};

} // namespace fv::app
