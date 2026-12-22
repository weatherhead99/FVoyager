// Instrument profiles: reading TOML, matching files, the library of folders.
#include "testing.h"

#include "fv/core/Layout.h"
#include "fv/core/Metadata.h"
#include "fv/core/Profile.h"
#include "fv/core/ProfileLayout.h"

#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>

#include <cmath>
#include <filesystem>
#include <memory>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace fv;
namespace fs = std::filesystem;

namespace {

Metadata header(std::initializer_list<std::pair<const char*, const char*>> cards) {
    Metadata m;
    for (const auto& [key, value] : cards) m.append({key, value, ""});
    return m;
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

bool throwsWith(const std::string& text, const std::string& part) {
    try {
        Profile::parse(text, "p.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(part) != std::string::npos;
    }
    return false;
}

const char* kDeimos = R"toml(
version = 1
id = "deimos"
name = "DEIMOS (upgrade)"
description = "8 CCDs, 2 outputs each"

[match]
header = { INSTRUME = "DEIMOS*" }
hdus = [2, 16]

[detector_types.ccd]          # one design
size = [4096, 6144]
pitch_um = 15
outputs.L = { corner = "bottom-left", columns = [0, 2047] }

[layout]
key = { keyword = "EXTNAME", pattern = 'CCD(\d)_AMP([LR])' }
pitch_um = 15

[layout.detectors]
1 = { type = "ccd", x_mm = -92.4, y_mm = 0.0, turns = 0 }
2 = { type = "ccd", x_mm = -61.6, y_mm = 0.0, turns = 1 }

[world]
use_header = false
observed = 2026-12-22
)toml";

bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

/// Whether `m` takes source pixel (x, y) to frame pixel (fx, fy).
bool maps(const Affine2D& m, double x, double y, double fx, double fy) {
    const auto [gx, gy] = m.apply(x, y);
    return near(gx, fx) && near(gy, fy);
}

bool layoutThrows(const std::string& text, const std::string& part) {
    try {
        ProfileLayout layout(Profile::parse(text, "p.toml"));
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(part) != std::string::npos;
    }
    return false;
}

const char* kSmall = R"toml(
version = 1
id = "small"
[detector_types.small]
size = [4, 2]
pitch_um = 10
[layout]
detector = { keyword = "EXTNAME", pattern = 'D(\d+)' }
[layout.detectors]
1 = { type = "small", turns = 1 }
2 = { type = "small", turns = 3, x_mm = 0.1, y_mm = -0.05 }
)toml";

} // namespace

int main() {
    fv::test::run("read a profile", [] {
        const Profile p = Profile::parse(kDeimos, "deimos.toml");
        FV_CHECK(p.id() == "deimos");
        FV_CHECK(p.name() == "DEIMOS (upgrade)");
        FV_CHECK(p.description() == "8 CCDs, 2 outputs each");
        FV_CHECK(p.matchable());
        // TOML becomes JSON: tables, integers, floats, booleans, arrays, dates.
        const QJsonObject layout = p.part(QStringLiteral("layout"));
        FV_CHECK(layout.value(QStringLiteral("pitch_um")).toInteger() == 15);
        const QJsonObject d2 = layout.value(QStringLiteral("detectors")).toObject().value(QStringLiteral("2")).toObject();
        FV_CHECK(d2.value(QStringLiteral("x_mm")).toDouble() == -61.6);
        FV_CHECK(d2.value(QStringLiteral("turns")).toInteger() == 1);
        FV_CHECK(layout.value(QStringLiteral("key")).toObject().value(QStringLiteral("pattern")).toString() ==
                 QStringLiteral("CCD(\\d)_AMP([LR])"));
        const QJsonObject world = p.part(QStringLiteral("world"));
        FV_CHECK(world.value(QStringLiteral("use_header")).isBool() && !world.value(QStringLiteral("use_header")).toBool());
        FV_CHECK(world.value(QStringLiteral("observed")).toString() == QStringLiteral("2026-12-22"));
        const QJsonObject ccd = p.part(QStringLiteral("detector_types")).value(QStringLiteral("ccd")).toObject();
        FV_CHECK(ccd.value(QStringLiteral("size")).toArray().at(1).toInteger() == 6144);
        FV_CHECK(ccd.value(QStringLiteral("outputs")).toObject().contains(QStringLiteral("L")));
        FV_CHECK(p.detectorTypesUsed() == std::vector<std::string>{"ccd"});
        FV_CHECK(p.hasDetectorType("ccd") && !p.hasDetectorType("other"));
        FV_CHECK(p.part(QStringLiteral("plugins")).isEmpty());

        // The id defaults to the file's stem, the name to the id.
        const Profile bare = Profile::parse("version = 1\n", "/x/my-cam.toml");
        FV_CHECK(bare.id() == "my-cam" && bare.name() == "my-cam" && !bare.matchable());
    });

    fv::test::run("bad profiles", [] {
        FV_CHECK(throwsWith("id = \"x\"\n", "version = 1"));
        FV_CHECK(throwsWith("version = 2\n", "p.toml:1:"));
        FV_CHECK(throwsWith("version = 1\nid = \"a b\"\n", "may only hold"));
        FV_CHECK(throwsWith("version = 1\n[match\n", "p.toml:2:"));   // TOML syntax, with line
        FV_CHECK(throwsWith("version = 1\n[match]\nheaders = { A = \"b\" }\n", "unknown match condition"));
        FV_CHECK(throwsWith("version = 1\n[match.header]\nA = [1]\n", "match.header.A"));
        FV_CHECK(throwsWith("version = 1\n[match.header]\nA = { regex = \"(\" }\n", "bad regular expression"));
        FV_CHECK(throwsWith("version = 1\n[match]\nsize = [1]\n", "two whole numbers"));
        FV_CHECK(throwsWith("version = 1\n[match]\nhdus = [4, 2]\n", "lowest, highest"));
        FV_CHECK_THROWS(Profile::parse("version = 1\n"), std::runtime_error);   // no source: no id
    });

    fv::test::run("matching", [] {
        const Profile p = Profile::parse(kDeimos, "deimos.toml");
        const Metadata primary = header({{"INSTRUME", "deimos upgrade "}, {"EXPTIME", "30"}});
        const Metadata amp = header({{"EXTNAME", "CCD1_AMPL"}});
        ProfileMatchInput in{"d0042.fits", {&primary, &amp}, {{2048, 6144}, {2048, 6144}}};
        FV_CHECK(p.match(in) == 4 + 2);   // keyword (case-insensitive glob, trimmed) + HDU count
        in.imageSizes.resize(1);
        FV_CHECK(p.match(in) == 0);       // 1 image HDU: outside [2, 16]
        in.imageSizes = {{1, 1}, {1, 1}};
        const Metadata other = header({{"INSTRUME", "LRIS"}});
        in.headers = {&other};
        FV_CHECK(p.match(in) == 0);

        // Each kind of test.
        const auto score = [](const char* match, const ProfileMatchInput& input) {
            return Profile::parse(std::string("version = 1\n[match]\n") + match, "t.toml").match(input);
        };
        const Metadata h = header({{"OBSERVAT", "Keck"}, {"GAIN", "1.20D0"}, {"BINNED", "T"}, {"DETNAME", "ccd-07"}});
        const ProfileMatchInput hin{"raw_0007.fits", {nullptr, &h}, {{100, 50}}};
        FV_CHECK(score("header = { OBSERVAT = \"keck\" }", hin) == 4);           // exact, any case
        FV_CHECK(score("header = { OBSERVAT = \"K?c*\" }", hin) == 4);
        FV_CHECK(score("header = { OBSERVAT = \"Lick\" }", hin) == 0);
        FV_CHECK(score("header = { MISSING = \"*\" }", hin) == 0);               // absent keyword fails
        FV_CHECK(score("header = { GAIN = 1.2 }", hin) == 4);                    // number, FITS D exponent
        FV_CHECK(score("header = { GAIN = 1 }", hin) == 0);
        FV_CHECK(score("header = { BINNED = true }", hin) == 4);
        FV_CHECK(score("header = { BINNED = false }", hin) == 0);
        FV_CHECK(score("header = { DETNAME = { regex = 'CCD-\\d+' } }", hin) == 4);   // whole value, any case
        FV_CHECK(score("header = { DETNAME = { regex = 'CCD' } }", hin) == 0);        // anchored
        FV_CHECK(score("file = \"raw_*.FITS\"", hin) == 4);
        FV_CHECK(score("file = \"cal_*\"", hin) == 0);
        FV_CHECK(score("hdus = 1", hin) == 2);
        FV_CHECK(score("size = [100, 50]", hin) == 1);
        FV_CHECK(score("size = [50, 100]", hin) == 0);
        FV_CHECK(score("file = \"raw*\"\nhdus = 1\nsize = [100, 50]\nheader.OBSERVAT = \"Keck\"", hin) == 11);
    });

    fv::test::run("library", [] {
        QTemporaryDir tmp;
        FV_CHECK(tmp.isValid());
        const fs::path root = fs::path(QFile::encodeName(tmp.path()).toStdString());
        const fs::path shipped = root / "shipped", user = root / "user";
        FV_CHECK(ProfileLibrary({shipped, user}).profiles().empty());   // missing folders: none, no problems
        FV_CHECK(ProfileLibrary({shipped, user}).problems().empty());

        write(shipped / "deimos.toml", kDeimos);
        write(shipped / "lris.toml", "version = 1\nid = \"lris\"\n[match]\nheader.INSTRUME = \"LRIS*\"\n");
        write(shipped / "cam.toml", R"toml(
version = 1
[match]
file = "cam_*"
[layout.detectors]
A = { type = "e2v" }
B = { type = "sta" }
)toml");
        write(shipped / "detectors" / "e2v.toml", "size = [2048, 4096]\npitch_um = 15\n");
        write(shipped / "detectors" / "sta.toml", "size = [4096, 4096]\npitch_um = 10\n");
        write(shipped / "broken.toml", "version = 1\n[match\n");
        write(shipped / "notes.txt", "not a profile");
        write(shipped / "copy.toml", "version = 1\nid = \"lris\"\n");       // same id, same folder
        write(shipped / "missing-type.toml", "version = 1\n[layout.detectors]\nX = { type = \"nope\" }\n");

        ProfileLibrary lib({shipped, user});
        std::vector<std::string> ids;
        for (const Profile& p : lib.profiles()) ids.push_back(p.id());
        FV_CHECK((ids == std::vector<std::string>{"cam", "deimos", "lris"}));
        FV_CHECK(lib.problems().size() == 3);   // broken, the second "lris", the unknown type
        bool sawLine = false, sawDuplicate = false, sawType = false;
        for (const auto& problem : lib.problems()) {
            sawLine = sawLine || (problem.file.filename() == "broken.toml" && problem.message.find(":2:") != std::string::npos);
            sawDuplicate = sawDuplicate || problem.message.find("same id") != std::string::npos;
            sawType = sawType || problem.message.find("detectors/nope.toml") != std::string::npos;
        }
        FV_CHECK(sawLine && sawDuplicate && sawType);

        // Shared detector types are copied into the profiles that use them.
        const Profile* cam = lib.find("cam");
        FV_CHECK(cam && cam->hasDetectorType("e2v") && cam->hasDetectorType("sta"));
        FV_CHECK(cam->part(QStringLiteral("detector_types")).value(QStringLiteral("sta")).toObject()
                     .value(QStringLiteral("pitch_um")).toInteger() == 10);
        FV_CHECK(lib.find("cam")->file().filename() == "cam.toml");
        FV_CHECK(lib.find("nope") == nullptr);

        // The user's folder replaces by id, and its detector types replace
        // shared ones; a profile's own type still wins.
        write(user / "lris.toml", "version = 1\nid = \"lris\"\nname = \"Mine\"\n[match]\nheader.INSTRUME = \"LRIS*\"\n");
        write(user / "detectors" / "e2v.toml", "size = [2048, 4096]\npitch_um = 13.5\n");
        write(user / "deimos-own.toml", std::string(kDeimos).replace(std::string(kDeimos).find("id = \"deimos\""),
                                                                    13, "id = \"deimos2\""));
        ProfileLibrary lib2({shipped, user});
        FV_CHECK(lib2.find("lris") && lib2.find("lris")->name() == "Mine");
        FV_CHECK(lib2.find("cam")->part(QStringLiteral("detector_types")).value(QStringLiteral("e2v")).toObject()
                     .value(QStringLiteral("pitch_um")).toDouble() == 13.5);

        // Best match: the strongest; equal scores are a tie.
        const Metadata primary = header({{"INSTRUME", "DEIMOS"}});
        const ProfileMatchInput in{"d1.fits", {&primary}, {{1, 1}, {1, 1}}};
        const ProfileLibrary::Choice choice = lib2.best(in);
        FV_CHECK(choice.profile && choice.tie);   // deimos and deimos2 match alike
        FV_CHECK(lib2.matches(in).size() == 2 && lib2.matches(in).front().profile->id() == "deimos");
        write(user / "deimos-own.toml",
              "version = 1\nid = \"deimos2\"\n[match]\nheader = { INSTRUME = \"DEIMOS*\", X = 1 }\n");
        const Metadata x = header({{"INSTRUME", "DEIMOS"}, {"X", "1"}});
        const ProfileLibrary lib3({shipped, user});
        const ProfileMatchInput in3{"d1.fits", {&x}, {{1, 1}, {1, 1}}};
        FV_CHECK(lib3.best(in3).profile && lib3.best(in3).profile->id() == "deimos2" && !lib3.best(in3).tie);
        FV_CHECK(!lib3.best({"z.fits", {}, {}}).profile);
        FV_CHECK(ProfileLibrary::userDirectory().filename() == "profiles");
    });

    fv::test::run("profile layout", [] {
        // Quarter turns, offsets in mm, detectors by number.
        const ProfileLayout small(Profile::parse(kSmall, "small.toml"));
        FV_CHECK(near(small.pitchUm(), 10.0));
        const Metadata d1 = header({{"EXTNAME", "D01"}}), d2 = header({{"EXTNAME", "D2"}});
        const auto placed = small.place({{&d1, 4, 2}, {&d2, 4, 2}});
        FV_CHECK(placed && placed->size() == 2);
        if (placed && placed->size() == 2) {
            const Affine2D& a = (*placed)[0].toFrame;   // "01" is detector 1; a quarter turn
            FV_CHECK(maps(a, 0, 0, 1, 0) && maps(a, 3, 1, 0, 3));
            const Affine2D& b = (*placed)[1].toFrame;   // three quarter turns, at (10, -5) pixels
            FV_CHECK(maps(b, 0, 0, 10, -2) && maps(b, 3, 1, 11, -5));
            FV_CHECK(((*placed)[0].crop == PixelRect{0, 3, 0, 1}));
        }
        const Metadata d9 = header({{"EXTNAME", "D9"}}), none = header({{"OBJECT", "x"}});
        FV_CHECK(!small.place({{&d1, 4, 2}, {&d9, 4, 2}}));     // a detector it does not know
        FV_CHECK(!small.place({{&d1, 4, 2}, {&none, 4, 2}}));   // no EXTNAME
        FV_CHECK(!small.place({{&d1, 3, 2}}));                  // smaller than the detector

        // Another pitch is scaled into frame pixels of the reference pitch.
        const std::string mixed = R"toml(
version = 1
id = "mixed"
[detector_types.a]
size = [2, 2]
pitch_um = 10
[detector_types.b]
size = [2, 2]
pitch_um = 20
[layout]
detector = { value = "{CCD}" }
pitch_um = 10
[layout.detectors]
a1 = { type = "a" }
b1 = { type = "b", x_mm = 0.1 }
)toml";
        const Metadata b1 = header({{"CCD", "b1"}});
        const auto scaled = ProfileLayout(Profile::parse(mixed)).place({{&b1, 2, 2}});
        FV_CHECK(scaled && maps(scaled->front().toFrame, 0, 0, 10.5, 0.5) &&
                 maps(scaled->front().toFrame, 1, 0, 12.5, 0.5));
        std::string unpitched = mixed;
        unpitched.erase(unpitched.find("pitch_um = 10\n[layout.detectors]"), 14);
        FV_CHECK(layoutThrows(unpitched, "pitches differ"));

        // One key for both, from a pattern's two captures.
        const ProfileLayout deimos(Profile::parse(kDeimos));
        const Metadata ccd2l = header({{"EXTNAME", "CCD2_AMPL"}}), ccd1r = header({{"EXTNAME", "CCD1_AMPR"}});
        const auto at = deimos.slot({&ccd2l, 2048, 6144});
        FV_CHECK(at && at->detector == "2" && at->output == "L");
        FV_CHECK(!deimos.slot({&ccd1r, 2048, 6144}));   // R is no output of its type
        const auto turned = deimos.place({{&ccd2l, 2048, 6144}});
        FV_CHECK(turned && maps(turned->front().toFrame, 0, 0, 6143 - 4107, 0));

        // Malformed layouts say where.
        const std::string base = "version = 1\nid = \"b\"\n[detector_types.t]\nsize = [4, 4]\npitch_um = 10\n";
        FV_CHECK(layoutThrows(base + "[layout.detectors]\n1 = { type = \"t\" }\n", "b: layout: needs detector"));
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = \"{X}\"\n[layout.detectors]\n1 = { type = \"u\" }\n",
                              "is not defined"));
        FV_CHECK(layoutThrows(base + "outputs.A = { corner = \"left\" }\n[layout]\ndetector = \"{X}\"\n"
                                     "[layout.detectors]\n1 = { type = \"t\" }\n",
                              "corner must be"));
        FV_CHECK(layoutThrows(base + "outputs.A = { columns = [0, 4] }\n[layout]\ndetector = \"{X}\"\n"
                                     "[layout.detectors]\n1 = { type = \"t\" }\n",
                              "detector_types.t.outputs.A: columns must lie"));
        FV_CHECK(layoutThrows(base + "[layout]\nkey = \"{X}\"\ndetector = \"{X}\"\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "cannot be given"));
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = { keyword = \"X\", pattern = '(' }\n"
                                     "[layout.detectors]\n1 = { type = \"t\" }\n",
                              "pattern:"));
        FV_CHECK(!ProfileLayout::hasLayout(Profile::parse("version = 1\n", "plain.toml")));
    });

    fv::test::run("DEIMOS DTU profile", [] {
        const Profile dtu = Profile::read(fs::path(FV_PROFILES_DIR) / "deimos-dtu.toml");
        FV_CHECK(dtu.id() == "deimos-dtu");

        const Metadata primary5 = header({{"INSTR", "DEIMOS_DTU"}, {"DTU_FPTYPE", "SCI"}, {"DTU_POS", "5"}});
        const Metadata ampE = header({{"EXTNAME", "AMPE"}}), ampF = header({{"EXTNAME", "AMPF"}});
        const Metadata raw = header({{"EXTNAME", "ARCHON_RAW"}});
        FV_CHECK(dtu.match({"dtu.fits", {&primary5, &ampE, &ampF}, {{1100, 4110}, {1100, 4110}}}) > 0);
        const Metadata fcs = header({{"INSTR", "DEIMOS_DTU"}, {"DTU_FPTYPE", "FCS"}});
        FV_CHECK(dtu.match({"dtu.fits", {&fcs}, {}}) == 0);

        const auto layout = std::make_shared<ProfileLayout>(dtu);
        // CCD 5 (bottom row, not turned): its lower left at (33.11, -61.8) mm
        // is frame pixel (2207, -4120); F reads from the left corner, E from
        // the right, each after 50 prescan columns.
        const LayoutResult result = autoLayout({{&ampE, 1100, 4110, &primary5}, {&ampF, 1100, 4110, &primary5},
                                                {&raw, 2200, 4110, &primary5}},
                                               {layout, std::make_shared<DetsecLayout>(), std::make_shared<GridLayout>()});
        FV_CHECK(result.name == "DEIMOS DTU (science CCD)" && result.placements.size() == 3);
        if (result.placements.size() == 3) {
            const Placement& e = result.placements[0];
            const Placement& f = result.placements[1];
            FV_CHECK((f.crop == PixelRect{50, 1073, 0, 4103}) && (e.crop == PixelRect{50, 1073, 0, 4103}));
            FV_CHECK(maps(f.toFrame, 50, 0, 2207, -4120) && maps(f.toFrame, 1073, 4103, 3230, -17));
            FV_CHECK(maps(e.toFrame, 50, 0, 4254, -4120) && maps(e.toFrame, 1073, 0, 3231, -4120));
            // The raw readout goes to the right of the CCD, at its bottom.
            FV_CHECK(maps(result.placements[2].toFrame, 0, 0, 4319, -4120) && !result.placements[2].crop);
        }

        // CCD 1 (top row, half a turn): E's first pixel is its top-left corner.
        const Metadata primary1 = header({{"INSTR", "DEIMOS_DTU"}, {"DTU_FPTYPE", "SCI"}, {"DTU_POS", "1"}});
        const auto top = layout->place({{&ampE, 1100, 4110, &primary1}, {&ampF, 1100, 4110, &primary1}});
        FV_CHECK(top && maps((*top)[0].toFrame, 50, 0, -4255, 4119) && maps((*top)[1].toFrame, 50, 0, -2208, 4119));

        // Without DTU_POS, or with one not in the table, the profile does not apply.
        const Metadata nopos = header({{"INSTR", "DEIMOS_DTU"}});
        const Metadata pos9 = header({{"DTU_POS", "9"}});
        FV_CHECK(!layout->place({{&ampE, 1100, 4110, &nopos}}));
        FV_CHECK(!layout->place({{&ampE, 1100, 4110, &pos9}}));
        FV_CHECK(!layout->place({{&raw, 2200, 4110, &primary5}}));   // nothing but excluded sources

        // World coordinates: mm in the focal plane, the header's WCS unused.
        const ProfileWorld world = profileWorld(dtu);
        FV_CHECK(world.map && !world.useHeader);
        if (world.map) {
            FV_CHECK(near(world.map->scaleX, 0.015) && near(world.map->offsetX, 0.0075) && world.map->unit == "mm");
            FV_CHECK(world.map->nameX == "x" && world.map->nameY == "y" && world.map->valid());
            // CCD 5's lower-left edge (frame -0.5 from its first pixel) is
            // within half a pixel of 33.11 mm.
            FV_CHECK(std::abs(world.map->scaleX * 2206.5 + world.map->offsetX - 33.11) < 0.0075);
        }
        const ProfileWorld plain = profileWorld(Profile::parse("version = 1\n", "plain.toml"));
        FV_CHECK(!plain.map && plain.useHeader);
    });

    return fv::test::report();
}
