#pragma once
// A plugin in a small window, as MainWindow hosts it: an image view, the
// plugin's dock and a PluginHost. For tests of the bundled plugins' panels,
// built from the plugins' sources and run offscreen.

#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Region.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/TargetPicker.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QListWidget>
#include <QMainWindow>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>

#include <qwt_plot.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fv::test {

/// Runs the event loop for `ms`: queued recomputing and redraws happen.
inline void settle(int ms = 30) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

/// Keeps QSettings in a temporary folder instead of the user's.
class IsolatedSettings {
public:
    IsolatedSettings() {
        QCoreApplication::setOrganizationName(QStringLiteral("fvoyager-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("panel"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir_.path());
    }

private:
    QTemporaryDir dir_;
};

/// An image whose pixel (x, y) is value(x, y).
inline std::shared_ptr<ImageDocument> makeImage(int width, int height, const std::function<double(int, int)>& value) {
    dip::Image img({static_cast<dip::uint>(width), static_cast<dip::uint>(height)}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) *p++ = static_cast<float>(value(x, y));
    return std::make_shared<ImageDocument>(img);
}

inline void mouse(QWidget* on, QEvent::Type type, QPointF at, Qt::MouseButton button = Qt::LeftButton,
                  Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const bool move = type == QEvent::MouseMove;
    const Qt::MouseButtons down = type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::MouseButtons(button);
    QMouseEvent e(type, at, on->mapToGlobal(at), move ? Qt::NoButton : button, down, modifiers);
    QApplication::sendEvent(on, &e);
}

inline void key(QWidget* on, int code) {
    for (QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent e(type, code, Qt::NoModifier);
        QApplication::sendEvent(on, &e);
    }
}

/// `P` is the plugin, `Panel` its panel's class.
template <typename P, typename Panel>
struct PanelFixture {
    std::unique_ptr<QMainWindow> window = std::make_unique<QMainWindow>();
    ui::ImageView* view = new ui::ImageView;
    std::vector<Region> rois;
    QList<QAction*> toolActions;
    QString entry;                          ///< PluginMemory's entry; empty: no memory
    std::map<QString, QJsonObject> memory;  ///< by plugin id
    QString shown;                          ///< the target in the view; empty: none
    std::map<QString, ui::PluginHost::TargetView> targets;   ///< open; the one shown is as the view shows it
    std::vector<std::pair<ui::ImageView*, QString>> otherViews;
    std::unique_ptr<ui::PluginHost> host;
    P plugin;
    std::string id;
    QDockWidget* dock = nullptr;
    Panel* panel = nullptr;

    PanelFixture(const std::string& pluginId, std::shared_ptr<ImageDocument> image) : id(pluginId) {
        window->setCentralWidget(view);
        window->resize(1000, 900);
        ui::PluginHost::Backend b;
        b.addDock = [this](QDockWidget* d, Qt::DockWidgetArea area, ui::PanelGroup) {
            window->addDockWidget(area, d);
            dock = d;
        };
        b.addToolAction = [this](QAction* a) { toolActions.append(a); };
        b.rois = [this] { return rois; };
        b.setRoiColor = [this](const QString& name, const QColor& color) {
            for (Region& r : rois)
                if (QString::fromStdString(r.name) == name)
                    r.style.color = Rgba{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                                         static_cast<std::uint8_t>(color.blue()), 255};
            host->notifyRoisChanged();
        };
        b.displayName = [this] { return shown.isEmpty() ? QStringLiteral("test.fits") : shown; };
        b.shownTarget = [this] { return shown; };
        b.targets = [this] {
            std::vector<QString> names;
            for (const auto& [name, target] : targets) names.push_back(name);
            return names;
        };
        b.hasTarget = [this](const QString& name) { return targets.count(name) > 0; };
        b.target = [this](const QString& name) -> std::optional<ui::PluginHost::TargetView> {
            const auto it = targets.find(name);
            if (it == targets.end()) return std::nullopt;
            ui::PluginHost::TargetView t = it->second;
            if (name == shown) {
                t.frame = view->frame();
                t.plane = view->plane();
                t.rois = rois;
            }
            return t;
        };
        b.otherViews = [this] { return otherViews; };
        b.memoryEntry = [this] { return entry; };
        b.pluginMemory = [this](const QString& name) { return memory[name]; };
        b.setPluginMemory = [this](const QString& name, const QJsonObject& o) { memory[name] = o; };
        host = std::make_unique<ui::PluginHost>(view, b);
        host->registerPlugin(plugin, QString::fromStdString(id));
        plugin.initialize(*host);
        panel = window->findChild<Panel*>();
        if (image) view->setDocument(std::move(image));
        window->show();
        settle();
    }
    /// Opens a target, or gives it another image.
    void open(const QString& name, std::shared_ptr<ImageDocument> image) {
        Layer layer;
        layer.document = std::move(image);
        ui::PluginHost::TargetView& t = targets[name];
        t.frame = Frame{};
        t.frame.layers() = {layer};
        ++t.revision;
        if (name == shown) view->setFrame(t.frame);
        host->notifyTargetsChanged();
        settle();
    }
    /// Shows it in the view, with its own ROIs.
    void show(const QString& name) {
        if (!shown.isEmpty() && targets.count(shown) > 0) targets[shown].rois = rois;
        shown = name;
        rois = targets[name].rois;
        view->setFrame(targets[name].frame);
        host->notifyRoisChanged();
        host->notifyTargetsChanged();
        settle();
    }
    void close(const QString& name) {
        targets.erase(name);
        host->notifyTargetsChanged();
        settle();
    }
    void rename(const QString& from, const QString& to) {
        auto node = targets.extract(from);
        node.key() = to;
        targets.insert(std::move(node));
        if (shown == from) shown = to;
        host->notifyTargetRenamed(from, to);
        host->notifyTargetsChanged();
        settle();
    }
    /// Ticks (or unticks) `name` in the panel's list of targets to measure on.
    void keepTo(const QString& name, bool on = true) {
        auto* list = panel->template findChild<ui::TargetPicker*>()->template findChild<QListWidget*>();
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toString() == name) {
                list->item(i)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
                break;
            }
        settle();
    }
    /// Puts the panel behind another one's tab, as the user can.
    void hideBehindTab() {
        auto* other = new QDockWidget(QStringLiteral("other"), window.get());
        window->addDockWidget(window->dockWidgetArea(dock), other);
        window->tabifyDockWidget(dock, other);
        other->show();
        other->raise();
        settle();
    }
    ~PanelFixture() { window.reset(); }   // the canvas and panel before the host and plugin

    remote::PluginResult call(const QJsonObject& params = {}) {
        return host->callRemote(id, "get", QJsonDocument(params).toJson().toStdString());
    }
    QJsonObject json(const QJsonObject& params = {}) {
        return QJsonDocument::fromJson(QByteArray::fromStdString(call(params).json)).object();
    }

    QWidget* canvas() const { return view->canvas()->canvas(); }
    /// Canvas pixels of a frame point.
    QPointF screen(QPointF frame) const {
        const QwtPlot* p = view->canvas();
        return {p->canvasMap(QwtAxis::XBottom).transform(frame.x()), p->canvasMap(QwtAxis::YLeft).transform(frame.y())};
    }
    /// A left-drag on the image, from and to frame points.
    void drag(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse(canvas(), QEvent::MouseButtonPress, screen(from), Qt::LeftButton, modifiers);
        mouse(canvas(), QEvent::MouseMove, screen((from + to) / 2), Qt::LeftButton, modifiers);
        mouse(canvas(), QEvent::MouseMove, screen(to), Qt::LeftButton, modifiers);
        mouse(canvas(), QEvent::MouseButtonRelease, screen(to), Qt::LeftButton, modifiers);
        settle();
    }
    ui::SeriesPlot* plot() const { return panel->template findChild<ui::SeriesPlot*>(); }
    const std::vector<ui::PlotCurve>& curves() const { return plot()->curves(); }
};

/// A named 1-D array of a plugin's reply; empty if it is not there.
inline std::vector<double> array(const remote::PluginResult& r, const std::string& name) {
    for (const auto& a : r.arrays)
        if (a.name == name) {
            const auto* p = static_cast<const double*>(a.image.Origin());
            return {p, p + a.image.NumberOfPixels()};
        }
    return {};
}

} // namespace fv::test
