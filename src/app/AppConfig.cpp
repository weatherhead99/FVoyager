#include "AppConfig.h"

#include <QColor>
#include <QSettings>
#include <QString>

#include <filesystem>
#include <map>
#include <string>

namespace fv::app {

using fv::config::Key;
using fv::config::Type;
using fv::config::Value;

fv::config::Schema viewerSchema() {
    fv::config::Schema s{"fvoyager", "fvoyager.toml", "FVOYAGER_", {}};
    auto flag = [](std::string name, bool value, std::string help) {
        return Key{std::move(name), Type::Bool, Value(value), std::move(help), {}, {}, {}};
    };
    auto number = [](std::string name, std::int64_t value, std::string help, std::int64_t min, std::int64_t max) {
        return Key{std::move(name), Type::Int, Value(value), std::move(help), {}, min, max};
    };
    s.keys = {
        flag("canvas.live_panning", true, "redraw the image while dragging with the left button"),
        Key{"canvas.background", Type::String, Value(std::string("color")),
            "around the image and through NaN pixels: a colour, or the colour map's low end",
            {"color", "colormap"}, {}, {}},
        Key{"canvas.background_color", Type::String, Value(std::string("#000000")),
            "the background colour, as #rrggbb or a colour name", {}, {}, {}},
        flag("canvas.colored_histogram", true, "colour the stretched histogram with the colour map"),
        flag("panels.start_folded", true, "fold the panels to their tabs at start-up"),
        Key{"files.dropped", Type::String, Value(std::string("open")),
            "files dropped on the window: open them in the current view, or add them as targets",
            {"open", "targets"}, {}, {}},
        number("files.open", 16, "files kept open for the next read", 1, 1000),
        number("files.memory_mb", 1024, "what open files may hold decompressed (gzipped FITS), in MB", 0, 1 << 20),
        Key{"files.read_in_parts", Type::Double, Value(20.0),
            "read an image in parts from disk, as shown, when larger than this share of memory (percent; 0: never)",
            {}, 0.0, 100.0},
        Key{"files.whole_read_limit", Type::Double, Value(50.0),
            "refuse to read an image read in parts whole (Python data, Image Math) above this share of memory "
            "(percent)",
            {}, 0.1, 100.0},
        flag("files.remember_views", true, "remember how each file was shown, between runs"),
        flag("pyramid.enabled", true, "draw zoomed-out images and histograms from the resolution pyramid"),
        number("pyramid.memory_mb", 512, "memory for the pyramid's zoomed-out tiles, in MB", 16, 1 << 20),
        number("pyramid.colored_tiles_mb", 256, "memory for tiles already coloured, in MB", 16, 1 << 20),
        flag("remote.enabled", true, "accept connections from Python (the fvoyager package), local only"),
        Key{"remote.name", Type::String, Value(std::string()),
            "the viewer's name for fv.connect(\"NAME\") (empty: the first free one)", {}, {}, {}},
    };
    return s;
}

fv::config::Config& appConfig() {
    static fv::config::Config config(viewerSchema());
    return config;
}

QString migrateOldSettings() {
    // QSettings key -> config key, and how to read it.
    struct Old {
        const char* qkey;
        const char* key;
        Type type;
    };
    static const Old olds[] = {
        {"canvas/livePanning", "canvas.live_panning", Type::Bool},
        {"canvas/coloredHistogram", "canvas.colored_histogram", Type::Bool},
        {"window/foldPanels", "panels.start_folded", Type::Bool},
        {"files/openFiles", "files.open", Type::Int},
        {"files/openFilesMemoryMB", "files.memory_mb", Type::Int},
        {"memory/rememberFiles", "files.remember_views", Type::Bool},
        {"pyramid/enabled", "pyramid.enabled", Type::Bool},
        {"pyramid/memoryMB", "pyramid.memory_mb", Type::Int},
        {"pyramid/colouredTilesMB", "pyramid.colored_tiles_mb", Type::Int},
        {"remote/enabled", "remote.enabled", Type::Bool},
    };
    QSettings store;
    std::map<std::string, Value> values;
    QStringList found;
    for (const Old& o : olds) {
        const QString q = QString::fromLatin1(o.qkey);
        if (!store.contains(q)) continue;
        found << q;
        const QVariant v = store.value(q);
        if (o.type == Type::Bool) values[o.key] = Value(v.toBool());
        else values[o.key] = Value(static_cast<std::int64_t>(v.toLongLong()));
    }
    if (store.contains(QStringLiteral("files/dropAction"))) {
        found << QStringLiteral("files/dropAction");
        values["files.dropped"] = Value(store.value(QStringLiteral("files/dropAction")).toString() ==
                                                QLatin1String("targets")
                                            ? std::string("targets")
                                            : std::string("open"));
    }
    if (store.contains(QStringLiteral("canvas/backgroundMode"))) {
        found << QStringLiteral("canvas/backgroundMode");
        values["canvas.background"] = Value(std::string(
            store.value(QStringLiteral("canvas/backgroundMode")).toString() == QLatin1String("colormap") ? "colormap"
                                                                                                        : "color"));
    }
    if (store.contains(QStringLiteral("canvas/backgroundColor"))) {
        found << QStringLiteral("canvas/backgroundColor");
        const QColor c(store.value(QStringLiteral("canvas/backgroundColor")).toString());
        if (c.isValid()) values["canvas.background_color"] = Value(c.name().toStdString());
    }
    if (found.isEmpty()) return {};
    fv::config::Config& config = appConfig();
    std::error_code ec;
    if (!config.userFile().empty() && !std::filesystem::exists(config.userFile(), ec)) {
        const std::string error = config.saveUser(values);
        if (!error.empty()) return QString::fromStdString(error);   // keep them for the next try
    }
    for (const QString& q : found) store.remove(q);
    return {};
}

} // namespace fv::app
