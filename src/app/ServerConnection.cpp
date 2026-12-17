#include "ServerConnection.h"

#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteTileSource.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <memory>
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

/// The gist of ssh's stderr: its last two lines, without banners of '@'
/// (a changed host key prints a screenful ending in the reason).
QString sshError(const QByteArray& stderrText) {
    QStringList lines;
    for (const QString& line : QString::fromLocal8Bit(stderrText).split(QLatin1Char('\n'))) {
        const QString t = line.trimmed();
        if (!t.isEmpty() && !t.startsWith(QLatin1Char('@'))) lines << t;
    }
    while (lines.size() > 2) lines.removeFirst();
    return lines.join(QLatin1Char(' '));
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

// --- listing ----------------------------------------------------------------------

namespace {

class ListJob : public ServerJob {
public:
    ListJob(const QString& host, QObject* parent, ServerConnection::ListDone done)
        : ServerJob(parent), host_(host), done_(std::move(done)) {
        if (host.isEmpty()) {   // reading a directory: quick, but report from the event loop like ssh
            QTimer::singleShot(0, this, [this] {
                std::vector<remote::ConnectionInfo> out;
                for (remote::ConnectionInfo& info : remote::listViewers(remote::defaultRuntimeDirectory()))
                    if (info.pid != remote::currentProcessId()) out.push_back(std::move(info));
                finish(std::move(out), {});
            });
            return;
        }
        ssh_ = new QProcess(this);
        connect(ssh_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) finish(std::nullopt, tr("Could not run ssh: %1").arg(ssh_->errorString()));
        });
        connect(ssh_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            if (status != QProcess::NormalExit || code != 0) {
                const QString err = sshError(ssh_->readAllStandardError());
                finish(std::nullopt,
                       tr("ssh %1 failed: %2").arg(host_, err.isEmpty() ? tr("exit code %1").arg(code) : err));
                return;
            }
            finish(parse(QString::fromUtf8(ssh_->readAllStandardOutput())), {});
        });
        QTimer::singleShot(30000, this, [this] {
            ssh_->kill();
            finish(std::nullopt, tr("ssh %1 did not finish within 30 s").arg(host_));
        });
        ssh_->start(QStringLiteral("ssh"),
                    sshBase(host) << QStringLiteral("sh -c ") + shellQuote(QString::fromUtf8(kListScript)));
        ssh_->closeWriteChannel();
    }

private:
    static std::vector<remote::ConnectionInfo> parse(const QString& text) {
        std::vector<remote::ConnectionInfo> out;
        const QStringList chunks = text.split(QLatin1Char('\n') + kMark);
        for (qsizetype i = 1; i < chunks.size(); ++i) {
            const qsizetype newline = chunks[i].indexOf(QLatin1Char('\n'));
            if (newline < 0) continue;
            if (auto info = remote::connectionFromJson(chunks[i].mid(newline + 1).toStdString()))
                out.push_back(std::move(*info));
        }
        return out;
    }

    void finish(std::optional<std::vector<remote::ConnectionInfo>> servers, const QString& error) {
        if (finished_) return;
        finished_ = true;
        if (servers) sortNewestFirst(*servers);
        if (ssh_) ssh_->disconnect(this);
        deleteLater();
        done_(std::move(servers), error);
    }

    QString host_;
    ServerConnection::ListDone done_;
    QProcess* ssh_ = nullptr;
    bool finished_ = false;
};

/// Probes `info` on a short-lived thread (a probe waits up to 0.7 s) and
/// calls `then` on `context`'s thread, unless `context` is gone by then.
void probeAsync(QObject* context, const remote::ConnectionInfo& info, std::function<void(bool)> then) {
    auto ok = std::make_shared<std::atomic<bool>>(false);
    QThread* thread = QThread::create([info, ok] { *ok = answers(info); });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    QObject::connect(thread, &QThread::finished, context, [ok, then = std::move(then)] { then(*ok); });
    thread->start();
}

} // namespace

ServerJob* ServerConnection::list(const QString& host, QObject* parent, ListDone done) {
    return new ListJob(host, parent, std::move(done));
}

// --- connecting ---------------------------------------------------------------------

class OpenJob : public ServerJob {
public:
    OpenJob(const QString& host, const remote::ConnectionInfo& info, QObject* parent, ServerConnection::OpenDone done)
        : ServerJob(parent), host_(host), info_(info), local_(info), done_(std::move(done)) {
        clock_.start();
        if (host.isEmpty()) {
            probeAsync(this, info_, [this](bool ok) {
                if (ok) succeed();
                else fail(tr("%1 does not answer").arg(QString::fromStdString(info_.name)));
            });
            return;
        }
        // Command and event ports; the data port takes pushes from the
        // server's own host and is not needed (docs/DESIGN.md §8).
        local_.host = "127.0.0.1";
        local_.commandPort = remote::RemoteClient::freeLocalPort();
        local_.eventPort = remote::RemoteClient::freeLocalPort();
        local_.dataPort = 0;
        if (local_.commandPort == 0 || local_.eventPort == 0 || local_.commandPort == local_.eventPort) {
            QTimer::singleShot(0, this, [this] { fail(tr("No free local ports for the tunnel")); });
            return;
        }
        ssh_ = new QProcess(this);
        QStringList args = sshBase(host);
        args << QStringLiteral("-N") << QStringLiteral("-o") << QStringLiteral("ExitOnForwardFailure=yes");
        for (const auto& [localPort, remotePort] : {std::pair{local_.commandPort, info.commandPort},
                                                     std::pair{local_.eventPort, info.eventPort}})
            args << QStringLiteral("-L") << QStringLiteral("127.0.0.1:%1:127.0.0.1:%2").arg(localPort).arg(remotePort);
        ssh_->setStandardOutputFile(QProcess::nullDevice());
        connect(ssh_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) fail(tr("Could not run ssh: %1").arg(ssh_->errorString()));
        });
        connect(ssh_, &QProcess::finished, this, [this] {
            const QString err = sshError(ssh_->readAllStandardError());
            fail(tr("The SSH tunnel to %1 failed: %2").arg(host_, err.isEmpty() ? tr("ssh exited") : err));
        });
        connect(ssh_, &QProcess::started, this, [this] {
            ssh_->closeWriteChannel();
            probe();
        });
        ssh_->start(QStringLiteral("ssh"), args);
    }

private:
    /// Until the server answers through the tunnel, the ssh exits or 15 s pass.
    void probe() {
        probeAsync(this, local_, [this](bool ok) {
            if (finished_) return;
            if (ok) succeed();
            else if (clock_.elapsed() > 15000) fail(tr("The SSH tunnel to %1 did not come up within 15 s").arg(host_));
            else QTimer::singleShot(150, this, [this] { probe(); });
        });
    }

    void succeed() {
        if (finished_) return;
        finished_ = true;
        std::unique_ptr<ServerConnection> c(new ServerConnection(host_, info_, local_, nullptr));
        if (ssh_) {
            ssh_->disconnect(this);
            c->adoptTunnel(ssh_);
            ssh_ = nullptr;
        }
        deleteLater();
        done_(std::move(c), {});
    }

    void fail(const QString& error) {
        if (finished_) return;
        finished_ = true;
        if (ssh_) {
            ssh_->disconnect(this);
            ssh_->kill();   // deleted with the job
        }
        deleteLater();
        done_(nullptr, error);
    }

    QString host_;
    remote::ConnectionInfo info_;
    remote::ConnectionInfo local_;
    ServerConnection::OpenDone done_;
    QProcess* ssh_ = nullptr;
    QElapsedTimer clock_;
    bool finished_ = false;
};

ServerJob* ServerConnection::open(const QString& host, const remote::ConnectionInfo& info, QObject* parent,
                                  OpenDone done) {
    return new OpenJob(host, info, parent, std::move(done));
}

void ServerConnection::adoptTunnel(QProcess* ssh) {
    ssh->setParent(this);
    ssh_ = ssh;
    connect(ssh, &QProcess::finished, this, [this] {
        const QString err = sshError(ssh_->readAllStandardError());
        poll_->stop();
        emit lost(err.isEmpty() ? tr("the SSH tunnel closed") : err);
    });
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

void ServerConnection::inBackground(QObject* context, std::chrono::milliseconds timeout, Work work) const {
    auto apply = std::make_shared<std::function<void()>>();
    QThread* thread = QThread::create([info = local_, timeout, work = std::move(work), apply] {
        try {
            remote::RemoteClient client(info, timeout);
            *apply = work(client);
        } catch (...) {   // work catches its own; the client cannot fail to construct for a valid info
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, context, [apply] {
        if (*apply) (*apply)();
    });
    thread->start();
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
