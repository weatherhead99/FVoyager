// Instrument profiles: reading TOML, matching files, the library of folders.
#include "testing.h"

#include "fv/core/Metadata.h"
#include "fv/core/Profile.h"

#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>

#include <filesystem>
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

    return fv::test::report();
}
