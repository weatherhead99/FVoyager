#include "ServerConnection.h"

#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteTileSource.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

namespace fv::app {

namespace {

const QString kMark = QStringLiteral("@@FVOYAGER-CONNECTION-FILE ");

// Lists the connection files of live processes in the runtime directory on
// the remote host; mirrors fv::remote::defaultRuntimeDirectory() and
// python/src/fvoyager/ssh.py.
const char* const kListScript = R"SH(
if [ -n "${FVOYAGER_RUNTIME_DIR:-}" ]; then d=$FVOYAGER_RUNTIME_DIR
elif [ -n "${XDG_RUNTIME_DIR:-}" ]; then d=$XDG_RUNTIME_DIR/fvoyager
elif [ "$(uname)" = Darwin ]; then d="$HOME/Library/Application Support/FVoyager/runtime"
else d=$HOME/.local/share/fvoyager/runtime
fi
for f in "$d"/viewer-*.json; do
  [ -f "$f" ] || continue
  pid=$(sed -n 's/.*"pid": *\([0-9][0-9]*\).*/\1/p' "$f")
  [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || continue
  printf '\n%s%s\n' "@@FVOYAGER-CONNECTION-FILE " "$f"
  cat "$f"
done
)SH";

QStringList sshBase(const QString& host) {
    return {QStringLiteral("-o"), QStringLiteral("BatchMode=yes"), QStringLiteral("-o"),
            QStringLiteral("ConnectTimeout=10"), host};
}

/// POSIX shell single quotes around `text`.
QString shellQuote(QString text) {
    return QLatin1Char('\'') + text.replace(QLatin1Char('\''), QStringLiteral("'\\''")) + QLatin1Char('\'');
}

void sortNewestFirst(std::vector<remote::ConnectionInfo>& servers) {
    std::sort(servers.begin(), servers.end(),
              [](const remote::ConnectionInfo& a, const remote::ConnectionInfo& b) { return a.started > b.started; });
}

/// True once the server answers through `info` (the tunnel is up).
bool answers(const remote::ConnectionInfo& info) {
    try {
        remote::RemoteClient probe(info, std::chrono::milliseconds(700));
        probe.hello();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

std::optional<std::vector<remote::ConnectionInfo>> ServerConnection::list(const QString& host, QString* error) {
    std::vector<remote::ConnectionInfo> out;
    if (host.isEmpty()) {
        for (remote::ConnectionInfo& info : remote::listViewers(remote::defaultRuntimeDirectory()))
            if (info.pid != remote::currentProcessId()) out.push_back(std::move(info));
        sortNewestFirst(out);
        return out;
    }

    QProcess ssh;
    ssh.start(QStringLiteral("ssh"), sshBase(host) << QStringLiteral("sh -c ") + shellQuote(QString::fromUtf8(kListScript)));
    if (!ssh.waitForStarted(5000)) {
        if (error) *error = tr("Could not run ssh: %1").arg(ssh.errorString());
        return std::nullopt;
    }
    ssh.closeWriteChannel();
    if (!ssh.waitForFinished(30000)) {
        ssh.kill();
        if (error) *error = tr("ssh %1 did not finish within 30 s").arg(host);
        return std::nullopt;
    }
    if (ssh.exitStatus() != QProcess::NormalExit || ssh.exitCode() != 0) {
        const QString err = QString::fromLocal8Bit(ssh.readAllStandardError()).trimmed();
        if (error)
            *error = tr("ssh %1 failed: %2").arg(host, err.isEmpty() ? tr("exit code %1").arg(ssh.exitCode()) : err);
        return std::nullopt;
    }
    const QString text = QString::fromUtf8(ssh.readAllStandardOutput());
    const QStringList chunks = text.split(QLatin1Char('\n') + kMark);
    for (qsizetype i = 1; i < chunks.size(); ++i) {
        const qsizetype newline = chunks[i].indexOf(QLatin1Char('\n'));
        if (newline < 0) continue;
        if (auto info = remote::connectionFromJson(chunks[i].mid(newline + 1).toStdString()))
            out.push_back(std::move(*info));
    }
    sortNewestFirst(out);
    return out;
}

std::unique_ptr<ServerConnection> ServerConnection::open(const QString& host, const remote::ConnectionInfo& info,
                                                         QString* error, QObject* parent) {
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return nullptr;
    };
    if (host.isEmpty()) {
        if (!answers(info)) return fail(tr("%1 does not answer").arg(QString::fromStdString(info.name)));
        return std::unique_ptr<ServerConnection>(new ServerConnection(host, info, info, parent));
    }

    // Command and event ports; the data port takes pushes from the server's
    // own host and is not needed (docs/DESIGN.md §8).
    remote::ConnectionInfo local = info;
    local.host = "127.0.0.1";
    local.commandPort = remote::RemoteClient::freeLocalPort();
    local.eventPort = remote::RemoteClient::freeLocalPort();
    local.dataPort = 0;
    if (local.commandPort == 0 || local.eventPort == 0 || local.commandPort == local.eventPort)
        return fail(tr("No free local ports for the tunnel"));

    auto* ssh = new QProcess;
    QStringList args = sshBase(host);
    args << QStringLiteral("-N") << QStringLiteral("-o") << QStringLiteral("ExitOnForwardFailure=yes");
    for (const auto& [localPort, remotePort] : {std::pair{local.commandPort, info.commandPort},
                                                 std::pair{local.eventPort, info.eventPort}})
        args << QStringLiteral("-L") << QStringLiteral("127.0.0.1:%1:127.0.0.1:%2").arg(localPort).arg(remotePort);
    ssh->setStandardOutputFile(QProcess::nullDevice());
    ssh->start(QStringLiteral("ssh"), args);
    if (!ssh->waitForStarted(5000)) {
        const QString message = tr("Could not run ssh: %1").arg(ssh->errorString());
        delete ssh;
        return fail(message);
    }
    ssh->closeWriteChannel();

    QElapsedTimer clock;
    clock.start();
    while (!answers(local)) {
        if (ssh->state() == QProcess::NotRunning || ssh->waitForFinished(100)) {
            const QString err = QString::fromLocal8Bit(ssh->readAllStandardError()).trimmed();
            delete ssh;
            return fail(tr("The SSH tunnel to %1 failed: %2").arg(host, err.isEmpty() ? tr("ssh exited") : err));
        }
        if (clock.elapsed() > 15000) {
            ssh->kill();
            ssh->waitForFinished(2000);
            delete ssh;
            return fail(tr("The SSH tunnel to %1 did not come up within 15 s").arg(host));
        }
    }
    std::unique_ptr<ServerConnection> c(new ServerConnection(host, info, local, parent));
    ssh->setParent(c.get());
    c->ssh_ = ssh;
    connect(ssh, &QProcess::finished, c.get(), [c = c.get()] {
        const QString err = QString::fromLocal8Bit(c->ssh_->readAllStandardError()).trimmed();
        c->poll_->stop();
        emit c->lost(err.isEmpty() ? tr("the SSH tunnel closed") : err);
    });
    return c;
}

ServerConnection::ServerConnection(QString host, remote::ConnectionInfo info, remote::ConnectionInfo local,
                                   QObject* parent)
    : QObject(parent), host_(std::move(host)), info_(std::move(info)), local_(std::move(local)) {
    client_ = std::make_unique<remote::RemoteClient>(local_, std::chrono::milliseconds(15000));
    client_->subscribe();
    // 20 s: room for a server computing coarse tiles, but a dead one is
    // reported (healthChanged) without a long wait.
    fetcher_ = std::make_shared<remote::TileFetcher>(local_, std::size_t{256} << 20, std::chrono::seconds(20));
    queries_ = std::make_shared<remote::RemoteQueries>(local_, std::chrono::seconds(20));
    poll_ = new QTimer(this);
    connect(poll_, &QTimer::timeout, this, &ServerConnection::pollEvents);
    poll_->start(200);
}

ServerConnection::~ServerConnection() {
    if (ssh_) {
        disconnect(ssh_, nullptr, this, nullptr);
        ssh_->terminate();
        if (!ssh_->waitForFinished(2000)) ssh_->kill();
    }
}

QString ServerConnection::label() const {
    return (host_.isEmpty() ? QStringLiteral("local") : host_) + QLatin1Char(':') + QString::fromStdString(info_.name);
}

std::vector<remote::TargetSummary> ServerConnection::targets() { return client_->targets(); }

fv::Frame ServerConnection::frame(const std::string& target) {
    fv::Frame out;
    const std::string server = label().toStdString();
    const auto analyses = std::make_shared<remote::RemoteFrameServer>(queries_, target);
    for (const remote::LayerInfo& layer : client_->geometry(target))
        out.layers().push_back(remote::RemoteLayerPixels::makeLayer(fetcher_, server, target, layer, analyses));
    out.setLayoutName("remote");
    return out;
}

void ServerConnection::pollEvents() {
    // A server that stopped answering shows up in the fetcher's requests.
    if (const QString error = QString::fromStdString(fetcher_->lastError()); error != lastError_) {
        lastError_ = error;
        emit healthChanged(error);
    }
    // A stream of updates is followed at most this often (latest wins: the
    // window refetches the geometry, and tiles as it draws).
    try {
        while (const std::optional<remote::RemoteEvent> e = client_->nextEvent(std::chrono::milliseconds(0)))
            if (e->kind == remote::RemoteEvent::Kind::Target)
                emit targetEvent(QString::fromStdString(e->target), e->targetEvent);
    } catch (const std::exception&) {
        // A broken connection shows up as failed requests; keep polling.
    }
}

} // namespace fv::app
