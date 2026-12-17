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

class ServerConnection : public QObject {
    Q_OBJECT

public:
    /// Servers running on `host` (an SSH destination: a name from
    /// ~/.ssh/config or user@host; empty: this computer, without SSH), most
    /// recently started first, not counting this process. Blocks while ssh
    /// runs (up to ~30 s). Returns nullopt and sets `error` on failure.
    static std::optional<std::vector<remote::ConnectionInfo>> list(const QString& host, QString* error);

    /// Connects to a server `list` found: on another host, through a new
    /// SSH tunnel forwarding its command and event ports. Blocks until the
    /// server answers (up to ~15 s). Returns null and sets `error` on failure.
    static std::unique_ptr<ServerConnection> open(const QString& host, const remote::ConnectionInfo& info,
                                                  QString* error, QObject* parent = nullptr);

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

signals:
    /// A target on the server was added, updated, removed or displayed.
    void targetEvent(const QString& target, remote::TargetEvent event);
    /// The tunnel closed (ssh exited); the connection is unusable.
    void lost(const QString& why);
    /// Tile requests started failing (`error`), or work again (empty).
    void healthChanged(const QString& error);

private:
    ServerConnection(QString host, remote::ConnectionInfo info, remote::ConnectionInfo local, QObject* parent);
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
