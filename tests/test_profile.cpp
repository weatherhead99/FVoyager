// Instrument profiles: reading TOML, matching files, the library of folders.
#include "testing.h"

#include "fv/core/Layout.h"
#include "fv/core/Metadata.h"
#include "fv/core/Profile.h"
#include "fv/core/ProfileLayout.h"
#include "fv/core/io/Mosaic.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include <algorithm>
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
key = "{EXTNAME:CCD*_AMP*}"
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
detector = "{EXTNAME:D*}"
[layout.detectors]
1 = { type = "small", turns = 1 }
2 = { type = "small", turns = 3, x_mm = 0.1, y_mm = -0.05 }
)toml";

} // namespace

int main() {
    fv::test::run("exposure groups", [] {
        // Layer names: what tells the files apart.
        using fv::io::distinctNameParts;
        FV_CHECK((distinctNameParts({"/d/DTU_DT-SCI_1_flat_0.8_2026.627.fits", "/d/DTU_DT-SCI_5_flat_0.8_2026.627.fits"}) ==
                  std::vector<std::string>{"1", "5"}));
        FV_CHECK((distinctNameParts({"run_1_x.fits", "run_10_x.fits"}) == std::vector<std::string>{"1", "10"}));
        FV_CHECK((distinctNameParts({"a.fits.fz", "b.fits.gz"}) == std::vector<std::string>{"a", "b"}));
        FV_CHECK(fv::io::fileStem("/d/flat_0.8_2026.627.FITS.fz") == "flat_0.8_2026.627");
        FV_CHECK(fv::io::fileStem("run.h5") == "run" && fv::io::fileStem("frame_raw.raw") == "frame_raw");
        FV_CHECK(fv::io::fileStem("notes.txt") == "notes.txt" && fv::io::fileStem(".fits") == ".fits");
        FV_CHECK((distinctNameParts({"only.fits"}) == std::vector<std::string>{""}));

        const std::string base = "version = 1\nid = \"g\"\n";
        FV_CHECK(!ProfileGroup::of(Profile::parse(base)));
        const auto groupThrows = [&](const std::string& text, const std::string& what) {
            try {
                ProfileGroup::of(Profile::parse(base + text));
            } catch (const std::exception& e) {
                return std::string(e.what()).find(what) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(groupThrows("[group]\nfiles = \"*.fits\"\n", "same must list"));
        FV_CHECK(groupThrows("[group]\nsame = [\"A\"]\nfile = \"x\"\n", "unknown setting"));

        // A folder of files: two exposures, one other kind of file, one unreadable.
        QTemporaryDir dir;
        FV_CHECK(dir.isValid());
        const std::filesystem::path folder = dir.path().toStdString();
        for (const char* name : {"DT_1_a.fits", "DT_2_a.fits", "DT_3_b.fits", "DT_4_a.fits", "other_a.fits", "notes.txt"}) {
            QFile f(QString::fromStdString((folder / name).string()));
            FV_CHECK(f.open(QIODevice::WriteOnly));
        }
        std::vector<std::string> read;
        const auto reader = [&](const std::filesystem::path& p) -> std::optional<Metadata> {
            const std::string n = p.filename().string();
            read.push_back(n);
            if (n == "DT_4_a.fits") return std::nullopt;   // unreadable
            return header({{"SEQNUM", n.find("_b") != std::string::npos ? "8" : " 7"}});
        };
        const auto group = ProfileGroup::of(Profile::parse(base + "[group]\nfiles = \"dt_*.FITS\"\nsame = [\"seqnum\"]\n"));
        FV_CHECK(group && group->same == std::vector<std::string>{"SEQNUM"});
        if (group) {
            const auto members = group->members(folder / "DT_2_a.fits", reader);
            std::vector<std::string> names;
            for (const auto& m : members) names.push_back(m.filename().string());
            FV_CHECK((names == std::vector<std::string>{"DT_1_a.fits", "DT_2_a.fits"}));
            // Only files matching the glob were read.
            FV_CHECK(std::find(read.begin(), read.end(), "other_a.fits") == read.end());
            FV_CHECK(std::find(read.begin(), read.end(), "notes.txt") == read.end());
        }
        // The shipped DTU profile groups by SEQNUM.
        const auto dtu = ProfileGroup::of(Profile::read(std::filesystem::path(FV_PROFILES_DIR) / "deimos-dtu.toml"));
        FV_CHECK(dtu && dtu->files == QStringLiteral("DTU_DT-SCI_*.fits") && dtu->same == std::vector<std::string>{"SEQNUM"});
    });

    fv::test::run("layer labels", [] {
        // The template itself: literal text, whole values and glob parts.
        const HeaderTemplate t(QStringLiteral("CCD{DTU_POS} {EXTNAME:AMP*}"));
        FV_CHECK(t.parts() == 2);
        const Metadata ext = header({{"EXTNAME", "AMPE"}});
        const Metadata primary = header({{"DTU_POS", "5"}, {"EXTNAME", "PRIMARY"}});
        const auto filled = t.expand(&ext, &primary);   // the HDU's own EXTNAME wins over the primary's
        FV_CHECK(filled && filled->text == QStringLiteral("CCD5 E") && filled->parts == QStringList({"5", "E"}));
        FV_CHECK(!t.expand(&ext, nullptr));   // DTU_POS missing
        const Metadata other = header({{"EXTNAME", "BIAS"}});
        FV_CHECK(!t.expand(&other, &primary));   // EXTNAME does not match AMP*
        const auto bad = [](const char* text, const std::string& what) {
            try {
                HeaderTemplate{QString::fromLatin1(text)};
            } catch (const std::invalid_argument& e) {
                return std::string(e.what()).find(what) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(bad("", "empty"));
        FV_CHECK(bad("CCD", "no {KEYWORD}"));
        FV_CHECK(bad("{EXTNAME", "unbalanced"));
        FV_CHECK(bad("{EXTNAME:AMPE}", "without '*'"));

        // [labels] in a profile.
        const std::string base = "version = 1\nid = \"l\"\n";
        FV_CHECK(!ProfileLabels::of(Profile::parse(base)));
        const auto labels = ProfileLabels::of(Profile::parse(base + "[labels]\nlayer = \"{DTU_POS}{EXTNAME:AMP*}\"\n"));
        FV_CHECK(labels && labels->layerLabel(&ext, &primary) == std::optional<std::string>("5E"));
        FV_CHECK(labels && !labels->layerLabel(&other, &primary));
        const auto labelsThrow = [&](const std::string& text, const std::string& what) {
            try {
                ProfileLabels::of(Profile::parse(base + text));
            } catch (const std::exception& e) {
                return std::string(e.what()).find(what) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(labelsThrow("[labels]\nlayer = \"CCD\"\n", "l: labels.layer: has no {KEYWORD}"));
        FV_CHECK(labelsThrow("[labels]\nlayer = 3\n", "must be a template"));
        FV_CHECK(labelsThrow("[labels]\nlayers = \"{X}\"\n", "unknown setting"));
        // Save Current Settings as Profile copies it with the rest of the base.
        const Profile withLabels = Profile::parse(base + "[labels]\nlayer = \"{DTU_POS}\"\n");
        ProfileDraft draft;
        draft.id = "copy";
        draft.base = &withLabels;
        FV_CHECK(draftProfile(draft).value(QStringLiteral("labels")).toObject().value(QStringLiteral("layer")).toString() ==
                 QStringLiteral("{DTU_POS}"));
    });

    fv::test::run("header sections to ignore", [] {
        const std::string base = "version = 1\nid = \"s\"\n";
        FV_CHECK(!ProfileSections::of(Profile::parse(base)));
        const auto s = ProfileSections::of(Profile::parse(base + "[sections]\nignore = [\"DETSEC\", \" biassec \"]\n"));
        FV_CHECK(s && s->ignore == (std::vector<std::string>{"DETSEC", "BIASSEC"}));
        const auto sectionsThrow = [&](const std::string& text, const std::string& what) {
            try {
                ProfileSections::of(Profile::parse(base + text));
            } catch (const std::exception& e) {
                return std::string(e.what()).find(what) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(sectionsThrow("[sections]\nignored = [\"DETSEC\"]\n", "s: sections: unknown setting \"ignored\""));
        FV_CHECK(sectionsThrow("[sections]\nignore = \"DETSEC\"\n", "s: sections.ignore: must be a list"));
        FV_CHECK(sectionsThrow("[sections]\nignore = [3]\n", "must be a list"));
        FV_CHECK(sectionsThrow("[sections]\n", "must be a list"));
    });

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
        FV_CHECK(layout.value(QStringLiteral("key")).toString() == QStringLiteral("{EXTNAME:CCD*_AMP*}"));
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
        FV_CHECK(throwsWith("version = 1\n[match.header]\nA = { regex = \"x\" }\n", "glob"));   // no regexes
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
        FV_CHECK(score("header = { DETNAME = \"ccd-?*\" }", hin) == 4);   // whole value, any case
        FV_CHECK(score("header = { DETNAME = \"CCD\" }", hin) == 0);      // the whole value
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
detector = "{CCD}"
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

        // One key for both, from a glob's two '*'s.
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
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = { keyword = \"X\" }\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "must be a template"));
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = \"{X:ABC}\"\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "without '*'"));
        FV_CHECK(layoutThrows(base + "[layout]\nkey = \"{X}\"\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "needs two parts"));
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = \"{X\"\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "unbalanced"));
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = \"CCD\"\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "no {KEYWORD}"));
        {
            // Templates: literal text, ? and case-insensitive globs, two keywords for a key.
            const std::string t = base + "outputs.L = { columns = [0, 1] }\noutputs.R = { columns = [2, 3] }\n"
                                         "[layout]\nkey = \"{CHIP}{EXTNAME:amp?_*}\"\n"
                                         "[layout.detectors]\nn7 = { type = \"t\" }\n";
            const ProfileLayout glob(Profile::parse(t));
            const Metadata h = header({{"CHIP", "n7"}, {"EXTNAME", "AMP2_R"}});
            const auto named = glob.slot({&h, 4, 4});
            FV_CHECK(named && named->detector == "n7" && named->output == "R");
            const Metadata miss = header({{"CHIP", "n7"}, {"EXTNAME", "BIAS_R"}});
            FV_CHECK(!glob.slot({&miss, 4, 4}));
        }
        FV_CHECK(layoutThrows(base + "[layout]\ndetector = \"{X}\"\ncolumns_reversed = 3\n[layout.detectors]\n1 = { type = \"t\" }\n",
                              "columns_reversed: must be true, false"));
        // A flag's keyword may have a default for headers without it.
        const ProfileLayout defaulted(Profile::parse(
            base + "[layout]\ndetector = \"{X}\"\nrows_reversed = { keyword = \"UP\", is = false, default = true }\n"
                   "[layout.detectors]\n1 = { type = \"t\" }\n"));
        const Metadata x1 = header({{"X", "1"}});
        const auto flipped = defaulted.place({{&x1, 4, 4}});
        FV_CHECK(flipped && maps(flipped->front().toFrame, 0, 3, 0, 0));
        FV_CHECK(!ProfileLayout::hasLayout(Profile::parse("version = 1\n", "plain.toml")));
    });

    fv::test::run("the fast axis", [] {
        // 40 x 20 pixels read along y: the serial prescan of 3 is below the
        // image area as stored, the parallel prescan of 2 beside it.
        const std::string text = "version = 1\nid = \"f\"\n[detector_types.t]\nsize = [40, 20]\npitch_um = 10\n"
                                 "fast_axis = \"y\"\n"
                                 "outputs.A = { columns = [0, 19], serial_prescan = 3, parallel_prescan = 2 }\n"
                                 "outputs.B = { columns = [20, 39], corner = \"top-right\", fast_axis = \"x\", "
                                 "serial_prescan = 3, columns_reversed = true }\n"
                                 "[layout]\ndetector = \"{X}\"\noutput = \"{EXTNAME}\"\n"
                                 "[layout.detectors]\n1 = { type = \"t\" }\n";
        const ProfileLayout layout(Profile::parse(text));
        const Metadata a = header({{"X", "1"}, {"EXTNAME", "A"}}), b = header({{"X", "1"}, {"EXTNAME", "B"}});
        const auto placed = layout.place({{&a, 25, 30}, {&b, 25, 30}});
        FV_CHECK(placed && placed->size() == 2);
        if (!placed) return;
        FV_CHECK(((*placed)[0].scan == ScanOrder{false, false, true}) && ((*placed)[0].ccd == CcdSections{3, 2, 20, 20}));
        FV_CHECK(((*placed)[0].crop == PixelRect{2, 21, 3, 22}) && maps((*placed)[0].toFrame, 2, 3, 0, 0));
        FV_CHECK(((*placed)[1].scan == ScanOrder{true, false, false}) && ((*placed)[1].ccd == CcdSections{3, 0, 20, 20}));
        FV_CHECK(((*placed)[1].crop == PixelRect{2, 21, 0, 19}) && maps((*placed)[1].toFrame, 21, 0, 39, 19));
        std::string wrong = text;
        wrong.replace(wrong.find("fast_axis = \"y\""), 15, "fast_axis = \"z\"");
        FV_CHECK(layoutThrows(wrong, "fast_axis must be"));
    });

    fv::test::run("DEIMOS DTU profile", [] {
        const Profile dtu = Profile::read(fs::path(FV_PROFILES_DIR) / "deimos-dtu.toml");
        FV_CHECK(dtu.id() == "deimos-dtu");
        const auto sections = ProfileSections::of(dtu);
        FV_CHECK(sections && sections->ignore == (std::vector<std::string>{"DETSEC", "BIASSEC"}));

        const Metadata primary5 = header({{"INSTR", "DEIMOS_DTU"}, {"FPTYPE", "SCI"}, {"DTU_POS", "5"}});
        // Stored in readout order (TAPLR F: prescan first; TOP_UP T: first row read first).
        const Metadata ampE = header({{"EXTNAME", "AMPE"}, {"TAPLR", "F"}, {"TOP_UP", "T"}});
        const Metadata ampF = header({{"EXTNAME", "AMPF"}, {"TAPLR", "F"}, {"TOP_UP", "T"}});
        const Metadata raw = header({{"EXTNAME", "ARCHON_RAW"}});
        FV_CHECK(dtu.match({"dtu.fits", {&primary5, &ampE, &ampF}, {{1100, 4110}, {1100, 4110}}}) > 0);
        const Metadata fcs = header({{"INSTR", "DEIMOS_DTU"}, {"FPTYPE", "FCS"}});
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
            // Read from the bottom left, as stored; the raw readout has no readout geometry.
            FV_CHECK(e.scan == ScanOrder{} && f.scan == e.scan);
            FV_CHECK((e.ccd == CcdSections{50, 0, 1024, 4104}) && f.ccd == e.ccd);
            FV_CHECK(!result.placements[2].scan && !result.placements[2].ccd);
        }

        // CCD 1 (top row, half a turn): E's first pixel is its top-left corner.
        const Metadata primary1 = header({{"INSTR", "DEIMOS_DTU"}, {"FPTYPE", "SCI"}, {"DTU_POS", "1"}});
        const auto top = layout->place({{&ampE, 1100, 4110, &primary1}, {&ampF, 1100, 4110, &primary1}});
        FV_CHECK(top && maps((*top)[0].toFrame, 50, 0, -4255, 4119) && maps((*top)[1].toFrame, 50, 0, -2208, 4119));

        // Without DTU_POS, or with one not in the table, the profile does not apply.
        const Metadata nopos = header({{"INSTR", "DEIMOS_DTU"}});
        const Metadata pos9 = header({{"DTU_POS", "9"}});
        FV_CHECK(!layout->place({{&ampE, 1100, 4110, &nopos}}));
        FV_CHECK(!layout->place({{&ampE, 1100, 4110, &pos9}}));
        FV_CHECK(!layout->place({{&raw, 2200, 4110, &primary5}}));   // nothing but excluded sources

        // As the test bench writes CCD 5: 1094 x 4124 pixels, E stored with
        // its lines reversed (TAPLR T: prescan last) and both upside down
        // (TOP_UP F), so readout pixel (50, 0) is stored at (1043, 4123).
        const Metadata realE = header({{"EXTNAME", "AMPE"}, {"TAPLR", "T"}, {"TOP_UP", "F"}});
        const Metadata realF = header({{"EXTNAME", "AMPF"}, {"TAPLR", "F"}, {"TOP_UP", "F"}});
        const auto real = layout->place({{&realE, 1094, 4124, &primary5}, {&realF, 1094, 4124, &primary5}});
        FV_CHECK(real && real->size() == 2);
        if (real && real->size() == 2) {
            FV_CHECK(((*real)[0].crop == PixelRect{20, 1043, 20, 4123}) && ((*real)[1].crop == PixelRect{50, 1073, 20, 4123}));
            FV_CHECK(maps((*real)[0].toFrame, 1043, 4123, 4254, -4120) && maps((*real)[0].toFrame, 20, 20, 3231, -17));
            FV_CHECK(maps((*real)[1].toFrame, 50, 4123, 2207, -4120) && maps((*real)[1].toFrame, 1073, 20, 3230, -17));
            // The first pixel read: E's at the top right as stored, F's at the top left.
            FV_CHECK(((*real)[0].scan == ScanOrder{true, true, false}));
            FV_CHECK(((*real)[1].scan == ScanOrder{false, true, false}));
            FV_CHECK(((*real)[0].ccd == CcdSections{50, 0, 1024, 4104}));
        }
        const Metadata noLr = header({{"EXTNAME", "AMPE"}, {"TOP_UP", "T"}});
        FV_CHECK(!layout->place({{&noLr, 1094, 4124, &primary5}}));   // no TAPLR: the profile does not apply

        // One HDU shown on its own gets the readout a mosaic would give it.
        const auto alone = layout->placement({&realE, 1094, 4124, &primary5});
        FV_CHECK(alone && (alone->scan == ScanOrder{true, true, false}) && (alone->ccd == CcdSections{50, 0, 1024, 4104}));
        FV_CHECK(!layout->placement({&raw, 2200, 4110, &primary5}));    // excluded
        FV_CHECK(!layout->placement({&noLr, 1094, 4124, &primary5}));   // not known
        FV_CHECK(!layout->placement({&realE, 1094, 4124, &pos9}));

        // Not trimmed: each output whole, F then E side by side, and CCD 6
        // (left of 5 on the focal plane) moved nothing, CCD 5 along by what
        // CCD 6 grew (50 + 20 + 20 + 50 columns).
        ProfileLayout whole(dtu);
        whole.setTrimmed(false);
        FV_CHECK(layout->trimmed() && !whole.trimmed());
        const Metadata primary6 = header({{"INSTR", "DEIMOS_DTU"}, {"FPTYPE", "SCI"}, {"DTU_POS", "6"}});
        const auto spread = whole.place({{&realE, 1094, 4124, &primary5},
                                         {&realF, 1094, 4124, &primary5},
                                         {&realE, 1094, 4124, &primary6},
                                         {&realF, 1094, 4124, &primary6}});
        FV_CHECK(spread && spread->size() == 4);
        if (spread && spread->size() == 4) {
            // The frame box of a whole 1094 x 4124 output, in pixel centres.
            auto box = [](const Placement& p) {
                Bounds b;
                for (const auto& [cx, cy] : {std::pair{0.0, 0.0}, std::pair{1093.0, 0.0}, std::pair{0.0, 4123.0},
                                             std::pair{1093.0, 4123.0}}) {
                    const auto [px, py] = p.toFrame.apply(cx, cy);
                    b.include(px, py);
                }
                return b;
            };
            for (const Placement& p : *spread) FV_CHECK(!p.crop && p.scan && p.ccd);
            const Bounds e5 = box((*spread)[0]), f5 = box((*spread)[1]), e6 = box((*spread)[2]), f6 = box((*spread)[3]);
            FV_CHECK(near(f6.xMin, 53) && near(f6.xMax, 53 + 1093) && near(e6.xMin, 53 + 1094) && near(e6.xMax, 53 + 2187));
            FV_CHECK(near(f5.xMin, 2207 + 140) && near(e5.xMin, 2207 + 140 + 1094) && near(e5.xMax, 2207 + 140 + 2187));
            for (const Bounds& b : {e5, f5, e6, f6}) FV_CHECK(near(b.yMin, -4120) && near(b.yMax, -4120 + 4123));
            // Readout pixel (50, 0) of E, its first image pixel, is still
            // next to F's last image column: the outputs keep their order.
            FV_CHECK(maps((*spread)[0].toFrame, 1043, 4123, 2207 + 140 + 1094 + 20 + 1023, -4120));
        }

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

    fv::test::run("defaults and writing profiles", [] {
        // Orientation steps: every orientation round-trips, in at most two steps.
        for (const auto& a : {"flip_h", "flip_v", "left", "right"})
            for (const auto& b : {"", "flip_h", "flip_v", "left", "right"}) {
                std::vector<std::string> in{a};
                if (*b) in.push_back(b);
                const auto m = orientationFromSteps(in);
                FV_CHECK(m && isOrientation(*m));
                if (!m) continue;
                const std::vector<std::string> steps = orientationSteps(*m);
                FV_CHECK(steps.size() <= 2 && orientationFromSteps(steps) == m);
            }
        FV_CHECK(orientationSteps(Affine2D{}).empty());
        FV_CHECK(!orientationFromSteps({"sideways"}));
        FV_CHECK(orientationFromSteps({"left", "left"}) == orientationFromSteps({"right", "right"}));

        const Profile p = Profile::parse(R"toml(
version = 1
id = "d"
[defaults]
trims = [{ only = "DATASEC" }, { without = "BIASSEC" }]
turns = { "*AMPE" = "flip_h", "5 AMPE" = ["left", "flip_v"] }
hidden = ["ARCHON_RAW", "fcs*"]
)toml", "d.toml");
        const auto d = ProfileDefaults::of(p);
        FV_CHECK(d && d->trims.size() == 2 && d->turns.size() == 2 && d->hidden.size() == 2);
        if (d) {
            FV_CHECK(d->trims[0].mode == TrimMode::ShowOnly && d->trims[0].region == "DATASEC");
            FV_CHECK(d->trims[1].mode == TrimMode::Remove && d->trims[1].region == "BIASSEC");
            const ViewRecord r = d->record({"1 AMPE", "5 AMPE", "1 AMPF", "ARCHON_RAW", "FCS1"});
            FV_CHECK(r.settings.trims && r.settings.trims->size() == 2);
            FV_CHECK(r.settings.turns && r.settings.turns->size() == 2);
            if (r.settings.turns) {
                FV_CHECK(r.settings.turns->at("1 AMPE") == *orientationFromSteps({"flip_h"}));
                // The longest pattern wins: "5 AMPE" over "*AMPE".
                FV_CHECK(r.settings.turns->at("5 AMPE") == *orientationFromSteps({"left", "flip_v"}));
            }
            FV_CHECK(r.visible && r.visible->at("1 AMPF") && !r.visible->at("ARCHON_RAW") && !r.visible->at("FCS1"));
            FV_CHECK(!r.view && !r.levels && !r.settings.world);

            // What a record holds goes back to the same [defaults].
            const QJsonObject json = ProfileDefaults::toJson(r);
            FV_CHECK(json.value(QStringLiteral("trims")).toArray().size() == 2);
            FV_CHECK(json.value(QStringLiteral("hidden")).toArray().size() == 2);
            QJsonObject whole{{QStringLiteral("version"), 1}, {QStringLiteral("id"), QStringLiteral("d2")},
                              {QStringLiteral("defaults"), json}};
            const Profile again = Profile::parse(Profile::toToml(whole), "d2.toml");
            const auto d2 = ProfileDefaults::of(again);
            FV_CHECK(d2 && d2->record({"1 AMPE", "5 AMPE", "1 AMPF", "ARCHON_RAW", "FCS1"}) == r);
        }
        FV_CHECK(!ProfileDefaults::of(Profile::parse("version = 1\n", "x.toml")));
        auto bad = [](const char* defaults, const std::string& part) {
            try {
                ProfileDefaults::of(Profile::parse(std::string("version = 1\n[defaults]\n") + defaults, "b.toml"));
            } catch (const std::runtime_error& e) {
                return std::string(e.what()).find(part) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(bad("colormap = \"grey\"\n", "unknown setting"));
        FV_CHECK(bad("trims = [{ keep = \"DATASEC\" }]\n", "only = "));
        FV_CHECK(bad("turns = { A = \"sideways\" }\n", "flip_h"));
        FV_CHECK(bad("hidden = \"A\"\n", "list of layer names"));

        // A whole profile written out reads back the same: the DTU profile.
        const Profile dtu = Profile::read(fs::path(FV_PROFILES_DIR) / "deimos-dtu.toml");
        const std::string text = Profile::toToml(dtu.data());
        const Profile back = Profile::parse(text, "back.toml");
        FV_CHECK(Profile::toToml(back.data()) == text);
        FV_CHECK(back.id() == dtu.id() && back.name() == dtu.name());
        FV_CHECK(text.find("1 = {") != std::string::npos || text.find("'1' = {") != std::string::npos ||
                 text.find("\"1\" = {") != std::string::npos);   // detectors on one line each
        FV_CHECK(ProfileLayout::hasLayout(back) && profileWorld(back).map);
        FV_CHECK(!profileWorld(back).fixed);

        // A world map set by hand: scale and offset, any unit.
        const ProfileWorld fixed = profileWorld(Profile::parse(R"toml(
version = 1
[world]
scale = [0.015, -0.015]
offset = [-30.5, 61]
unit = "mm"
names = ["X", "Y"]
)toml", "w.toml"));
        FV_CHECK(fixed.fixed && fixed.map && fixed.map->scaleX == 0.015 && fixed.map->scaleY == -0.015);
        FV_CHECK(fixed.map && fixed.map->offsetX == -30.5 && fixed.map->offsetY == 61.0 && fixed.map->unit == "mm");
        FV_CHECK(fixed.map && fixed.map->nameX == "X" && fixed.map->nameY == "Y");
        auto badWorld = [](const char* world, const std::string& part) {
            try {
                (void)profileWorld(Profile::parse(std::string("version = 1\n[world]\n") + world, "b.toml"));
            } catch (const std::runtime_error& e) {
                return std::string(e.what()).find(part) != std::string::npos;
            }
            return false;
        };
        FV_CHECK(badWorld("scale = [1]\n", "two numbers"));
        FV_CHECK(badWorld("scale = [0, 1]\n", "non-zero"));

        // Save Current Settings as Profile: a draft from the DTU profile,
        // with defaults and a hand-set map, reads back with all of them.
        ProfileDraft draft;
        draft.id = "dtu-mine";
        draft.name = "DTU (mine)";
        draft.match = QJsonObject{{QStringLiteral("file"), QStringLiteral("DTU_DT-SCI_*.fits")}};
        draft.base = &dtu;
        if (d) draft.defaults = d->record({"1 AMPE", "5 AMPE", "1 AMPF", "ARCHON_RAW", "FCS1"});
        LinearWorld hand;
        hand.scaleX = hand.scaleY = 0.015;
        hand.unit = "mm";
        draft.world = hand;
        const Profile mine = Profile::parse(Profile::toToml(draftProfile(draft)), "mine.toml");
        FV_CHECK(mine.id() == "dtu-mine" && mine.name() == "DTU (mine)");
        FV_CHECK(mine.part(QStringLiteral("match")).value(QStringLiteral("file")).toString() == QStringLiteral("DTU_DT-SCI_*.fits"));
        FV_CHECK(ProfileLayout::hasLayout(mine) && mine.part(QStringLiteral("layout")) == dtu.part(QStringLiteral("layout")));
        FV_CHECK(mine.part(QStringLiteral("detector_types")) == dtu.part(QStringLiteral("detector_types")));
        FV_CHECK(mine.part(QStringLiteral("sections")) == dtu.part(QStringLiteral("sections")));
        const auto mineDefaults = ProfileDefaults::of(mine);
        FV_CHECK(mineDefaults && d && mineDefaults->record({"1 AMPE", "5 AMPE"}) == d->record({"1 AMPE", "5 AMPE"}));
        const ProfileWorld mineWorld = profileWorld(mine);
        FV_CHECK(mineWorld.fixed && mineWorld.map && *mineWorld.map == hand);

        // Without a base or anything to keep: only who it is, and [match] if given.
        ProfileDraft bare;
        bare.id = "bare";
        const QJsonObject bareJson = draftProfile(bare);
        FV_CHECK(bareJson.keys() == (QStringList{QStringLiteral("id"), QStringLiteral("version")}));
        FV_CHECK(!Profile::parse(Profile::toToml(bareJson), "bare.toml").matchable());
    });

    return fv::test::report();
}
