// fv::ViewMemory: JSON of records and settings, and the store of what was
// shown of each file between runs.
#include "fv/core/ViewMemory.h"

#include "testing.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <chrono>
#include <filesystem>

using namespace fv;
namespace fs = std::filesystem;

namespace {

fs::path path(const QString& s) { return fs::path(QFile::encodeName(s).toStdString()); }

void writeFile(const fs::path& file, const QByteArray& bytes, bool append = false) {
    QFile f(QString::fromStdString(file.string()));
    if (!f.open(append ? QIODevice::Append : QIODevice::WriteOnly)) {
        FV_CHECK(!"could not write a test file");
        return;
    }
    f.write(bytes);
}

ViewRecord fullRecord() {
    ViewRecord r;
    r.view = ViewRect{10.5, 200.0, -3.0, 150.25};
    r.plane = 2;
    r.levels = Levels{-12.5, 4000.0};
    r.perLayerLevels = false;
    r.stretch = Stretch::Asinh;
    r.colorMap = ColorMap::preset("viridis");
    r.contrastBias = ContrastBias{1.75, 0.375};
    r.visible = std::map<std::string, bool>{{"amp0", true}, {"amp1", false}};
    r.settings.trims = std::vector<Trim>{{TrimMode::ShowOnly, "DATASEC"}, {TrimMode::Remove, "BIASSEC"}};
    r.settings.turns = std::map<std::string, Affine2D>{{"amp0", Affine2D{-1, 0, 0, 1, 0, 0}},
                                                      {"amp1", Affine2D{0, -1, 1, 0, 0, 0}}};
    WorldSettings world;
    world.manual = LinearWorld{0.015, -30.0, 0.015, -15.0, "mm", "x", "y"};
    world.useHeader = false;
    world.headerAlt = 'B';
    r.settings.world = world;
    return r;
}

/// The store's file that remembers `file`.
QString memoryFileOf(const ViewMemory& memory, const fs::path& file) {
    const QString want = QFile::decodeName(QByteArray::fromStdString(ViewMemory::canonical(file).string()));
    const QDir dir(QString::fromStdString(memory.directory().string()));
    for (const QString& name : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        QFile f(dir.filePath(name));
        if (!f.open(QIODevice::ReadOnly)) continue;
        if (QJsonDocument::fromJson(f.readAll()).object()[QStringLiteral("path")].toString() == want)
            return dir.filePath(name);
    }
    return {};
}

/// Pretends `file` was last shown at `ms`.
void setLastShown(const ViewMemory& memory, const fs::path& file, std::int64_t ms) {
    const QString name = memoryFileOf(memory, file);
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly)) {
        FV_CHECK(!"no memory file");
        return;
    }
    QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    o[QStringLiteral("lastShown")] = static_cast<qint64>(ms);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.write(QJsonDocument(o).toJson());
}

FileMemory memoryOf(const fs::path& file, const std::string& key = "hdu:0") {
    FileMemory m;
    m.path = file;
    ViewRecord r;
    r.stretch = Stretch::Log;
    m.entries[key] = r;
    return m;
}

} // namespace

int main() {
    fv::test::run("record json round trip", [] {
        const ViewRecord r = fullRecord();
        const QJsonObject o = toJson(r);
        FV_CHECK(o[QStringLiteral("colorMap")].toString() == QStringLiteral("viridis"));   // a preset by name
        FV_CHECK(viewRecordFromJson(o) == r);
        // through text, as in a file
        FV_CHECK(viewRecordFromJson(QJsonDocument::fromJson(QJsonDocument(o).toJson()).object()) == r);

        ViewRecord custom;
        custom.colorMap = ColorMap({{0.0, Rgba{0, 0, 0, 255}}, {0.25, Rgba{10, 20, 30, 128}}, {1.0, Rgba{255, 0, 0, 255}}},
                                   "mine");
        const QJsonObject c = toJson(custom);
        FV_CHECK(c[QStringLiteral("colorMap")].isObject());
        const ViewRecord back = viewRecordFromJson(c);
        FV_CHECK(back == custom && back.colorMap->name() == "mine");

        FV_CHECK(toJson(ViewRecord{}).isEmpty());
        FV_CHECK(viewRecordFromJson(QJsonObject{}) == ViewRecord{});

        remote::FrameSettings empty;   // set but empty is not the same as unset
        empty.trims = std::vector<Trim>{};
        empty.turns = std::map<std::string, Affine2D>{};
        empty.world = WorldSettings{};
        FV_CHECK(frameSettingsFromJson(toJson(empty)) == empty);
        FV_CHECK(frameSettingsFromJson(toJson(remote::FrameSettings{})) == remote::FrameSettings{});
    });

    fv::test::run("malformed parts are skipped", [] {
        const QJsonObject o = QJsonDocument::fromJson(R"({
            "view": [5, 1, 0, 10],
            "plane": -1,
            "levels": ["low", 3],
            "perLayerLevels": "yes",
            "stretch": "wobbly",
            "colorMap": "no-such-map",
            "contrastBias": [0, 0.5],
            "visible": {"amp0": true, "amp1": 3},
            "settings": {
                "trims": [{"mode": "only", "region": "DATASEC"}, {"mode": "sideways", "region": "X"},
                          {"mode": "without"}],
                "turns": {"amp0": [0, 1, -1, 0, 0, 0], "amp1": [2, 0, 0, 2, 0, 0], "amp2": [1, 0]},
                "world": {"manual": {"scaleX": "big"}, "alt": "b"}
            },
            "somethingNew": 42
        })").object();
        const ViewRecord r = viewRecordFromJson(o);
        FV_CHECK(!r.view && !r.plane && !r.levels && !r.perLayerLevels && !r.stretch && !r.colorMap);
        FV_CHECK(!r.contrastBias);   // contrast must be above 0
        FV_CHECK(!viewRecordFromJson(QJsonObject{{QStringLiteral("contrastBias"), QJsonArray{2.0}}}).contrastBias);
        FV_CHECK(r.visible && r.visible->size() == 1 && r.visible->at("amp0"));
        FV_CHECK(r.settings.trims && r.settings.trims->size() == 1 && r.settings.trims->front().region == "DATASEC");
        FV_CHECK(r.settings.turns && r.settings.turns->size() == 1 && r.settings.turns->count("amp0"));
        FV_CHECK(r.settings.world && !r.settings.world->manual && r.settings.world->useHeader &&
                 r.settings.world->headerAlt == ' ');
    });

    fv::test::run("save and load", [] {
        QTemporaryDir tmp;
        FV_CHECK(tmp.isValid());
        const fs::path root = path(tmp.path());
        fs::create_directories(root / "data" / "sub");
        const fs::path file = root / "data" / "image.fits";
        writeFile(file, QByteArray(2880, ' '));
        ViewMemory memory(root / "store");

        FV_CHECK(!memory.load(file));
        FV_CHECK(memory.size() == 0);

        FileMemory m;
        m.path = root / "data" / "sub" / ".." / "image.fits";   // another spelling of the same file
        m.entries["hdu:1"] = fullRecord();
        m.entries["mosaic"] = memoryOf(file).entries["hdu:0"];
        QJsonObject plugin;
        plugin[QStringLiteral("file")] = QJsonObject{{QStringLiteral("geometry"), QStringLiteral("deimos")}};
        m.plugins["ccdregions"] = plugin;
        m.profile = "deimos-dtu";
        FV_CHECK(memory.save(m));
        FV_CHECK(memory.size() == 1);

        const auto loaded = memory.load(file);
        FV_CHECK(loaded && !loaded->changed);
        FV_CHECK(loaded->memory.path == ViewMemory::canonical(file));
        FV_CHECK(loaded->memory.entries.size() == 2);
        FV_CHECK(loaded->memory.entries.at("hdu:1") == fullRecord());
        FV_CHECK(loaded->memory.entries.at("mosaic").stretch == Stretch::Log);
        FV_CHECK(loaded->memory.plugins.at("ccdregions") == plugin);
        FV_CHECK(loaded->memory.profile == std::optional<std::string>("deimos-dtu"));
        FV_CHECK(!loaded->memory.untrimmed);
        FV_CHECK(loaded->memory.stamp == FileStamp::of(file) && loaded->memory.stamp.size == 2880);
        FV_CHECK(loaded->memory.lastShown > 0);

        // another file is not remembered by this one's
        const fs::path other = root / "data" / "other.fits";
        writeFile(other, "x");
        FV_CHECK(!memory.load(other));

        // a file that is not there has no stamp, but saving it still works
        FV_CHECK(FileStamp::of(root / "missing.fits").size == -1);
    });

    fv::test::run("a changed file keeps settings but not the view", [] {
        QTemporaryDir tmp;
        const fs::path root = path(tmp.path());
        const fs::path file = root / "image.fits";
        writeFile(file, QByteArray(2880, ' '));
        ViewMemory memory(root / "store");
        FileMemory m;
        m.path = file;
        m.entries["hdu:0"] = fullRecord();
        m.plugins["ccdregions"] = QJsonObject{{QStringLiteral("file"), QJsonObject{}}};
        FV_CHECK(memory.save(m));

        writeFile(file, QByteArray(2880, ' '), /*append=*/true);
        const auto loaded = memory.load(file);
        FV_CHECK(loaded && loaded->changed);
        const ViewRecord& r = loaded->memory.entries.at("hdu:0");
        FV_CHECK(!r.view && !r.plane && !r.levels && !r.perLayerLevels);
        FV_CHECK(r.stretch == fullRecord().stretch && r.colorMap == fullRecord().colorMap);
        FV_CHECK(r.contrastBias == fullRecord().contrastBias);
        FV_CHECK(r.visible == fullRecord().visible && r.settings == fullRecord().settings);
        FV_CHECK(loaded->memory.plugins.count("ccdregions") == 1);

        // saving again takes the new stamp
        FV_CHECK(memory.save(loaded->memory));
        FV_CHECK(!memory.load(file)->changed);
    });

    fv::test::run("forget", [] {
        QTemporaryDir tmp;
        const fs::path root = path(tmp.path());
        ViewMemory memory(root / "store");
        const fs::path a = root / "a.fits", b = root / "b.fits";
        writeFile(a, "a");
        writeFile(b, "b");
        FV_CHECK(memory.save(memoryOf(a)) && memory.save(memoryOf(b)));
        FV_CHECK(memory.size() == 2);

        FileMemory nothing;   // nothing to remember: forgets the file
        nothing.path = a;
        FV_CHECK(memory.save(nothing));
        FV_CHECK(!memory.load(a) && memory.load(b) && memory.size() == 1);
        nothing.profile = "";   // "no profile" chosen by hand is worth remembering
        FV_CHECK(memory.save(nothing) && memory.load(a) && memory.load(a)->memory.profile == std::optional<std::string>(""));
        fv::FileMemory whole = nothing;   // whole outputs, alone, are remembered too
        whole.profile.reset();
        whole.untrimmed = true;
        FV_CHECK(memory.save(whole) && memory.load(a) && memory.load(a)->memory.untrimmed);
        memory.forget(a);

        memory.forget(b);
        FV_CHECK(!memory.load(b) && memory.size() == 0);

        FV_CHECK(memory.save(memoryOf(a)) && memory.save(memoryOf(b)));
        writeFile(root / "store" / "notes.txt", "mine");
        writeFile(root / "store" / "readme.json", "{}");
        memory.forgetAll();
        FV_CHECK(memory.size() == 0 && !memory.load(a));
        FV_CHECK(fs::exists(root / "store" / "notes.txt") && fs::exists(root / "store" / "readme.json"));
    });

    fv::test::run("prune", [] {
        QTemporaryDir tmp;
        const fs::path root = path(tmp.path());
        ViewMemory memory(root / "store", ViewMemory::Limits{2, std::chrono::hours{24}});
        const fs::path a = root / "a.fits", b = root / "b.fits", c = root / "c.fits", gone = root / "gone.fits";
        for (const fs::path& f : {a, b, c, gone}) {
            writeFile(f, "data");
            FV_CHECK(memory.save(memoryOf(f)));
        }
        fs::remove(gone);   // not found now (a disk not mounted): kept
        const std::int64_t now = QDateTime::currentMSecsSinceEpoch(), hour = 3600 * 1000;
        setLastShown(memory, a, now - 3 * hour);
        setLastShown(memory, b, now - 2 * hour);
        setLastShown(memory, c, now - 48 * hour);   // too old
        setLastShown(memory, gone, now - 1 * hour);
        writeFile(root / "store" / (std::string(40, 'a') + ".json"), "not json");   // unreadable
        FV_CHECK(memory.size() == 5);

        FV_CHECK(memory.prune() == 3);   // the unreadable one, c by age, then a, the oldest beyond two
        FV_CHECK(memory.size() == 2);
        FV_CHECK(memory.load(gone) && memory.load(b));
        FV_CHECK(!memory.load(a) && !memory.load(c));
        FV_CHECK(memory.prune() == 0);
    });

    return fv::test::report();
}
