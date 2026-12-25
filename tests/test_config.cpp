// fv::config: layered TOML files, environment variables and the command
// line; saving the user's file.

#include "testing.h"

#include "fv/core/Config.h"

#include <toml++/toml.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace fs = std::filesystem;
using namespace fv::config;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-config-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

void setVariable(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

Schema schema() {
    Schema s{"test", "test.toml", "FVTEST_", {}};
    s.keys = {
        Key{"name", Type::String, Value(std::string()), "a name", {}, {}, {}},
        Key{"roots", Type::StringList, Value(std::vector<std::string>{}), "roots", {}, {}, {}},
        Key{"files.open", Type::Int, Value(std::int64_t(16)), "open", {}, 1, 1000},
        Key{"files.memory_mb", Type::Int, Value(std::int64_t(1024)), "memory", {}, 0, {}},
        Key{"files.dropped", Type::String, Value(std::string("open")), "dropped", {"open", "targets"}, {}, {}},
        Key{"live", Type::Bool, Value(true), "live", {}, {}, {}},
        Key{"share", Type::Double, Value(20.0), "a percentage", {}, 0.1, 100.0},
    };
    return s;
}

Locations locations(const std::string& tag) {
    Locations l;
    l.system = {tempDir() / tag / "etc"};
    l.user = tempDir() / tag / "user";
    return l;
}

void testLayers() {
    const Locations l = locations("layers");
    write(l.system[0] / "test.toml", "name = \"sys\"\n[files]\nopen = 8\nmemory_mb = 10\n");
    write(l.user / "test.toml", "roots = [\"/a\", \"/b\"]\nfiles.open = 32\nunknown = 1\nlive = \"no\"\n");
    write(tempDir() / "layers" / "extra.toml", "files.memory_mb = 20\n");
    setVariable("FVTEST_FILES_MEMORY_MB", "30");
    setVariable("FVTEST_LIVE", "off");
    Config c(schema());
    c.load(l, tempDir() / "layers" / "extra.toml");
    setVariable("FVTEST_FILES_MEMORY_MB", nullptr);
    setVariable("FVTEST_LIVE", nullptr);
    FV_CHECK(c.getString("name") == "sys");
    FV_CHECK(c.origin("name").source == Source::System);
    FV_CHECK(c.getStrings("roots") == (std::vector<std::string>{"/a", "/b"}));
    FV_CHECK(c.getInt("files.open") == 32);
    FV_CHECK(c.origin("files.open").source == Source::User);
    FV_CHECK(c.getInt("files.memory_mb") == 30);   // the environment beats --config
    FV_CHECK(c.origin("files.memory_mb").source == Source::Environment);
    FV_CHECK(c.getBool("live") == false);   // the file's "no" was refused, the variable's off taken
    FV_CHECK(c.problems().size() == 2);     // unknown key, wrong type
    FV_CHECK(c.setFromCommandLine("files.open", "64", "--open-files"));
    FV_CHECK(c.getInt("files.open") == 64);
    FV_CHECK(c.overridden("files.open"));
    FV_CHECK(!c.overridden("name"));
    FV_CHECK(!c.setFromCommandLine("files.open", "0", "--open-files"));      // below the minimum
    FV_CHECK(!c.setFromCommandLine("files.dropped", "nah", "--set"));         // not a choice
    FV_CHECK(!c.setFromCommandLine("nope", "1", "--set"));                    // unknown
    // Lists are separated by ";" on Windows, where ":" is part of a drive.
#ifdef _WIN32
    FV_CHECK(c.setFromCommandLine("roots", "/x;/y", "--set"));
#else
    FV_CHECK(c.setFromCommandLine("roots", "/x:/y", "--set"));
#endif
    FV_CHECK(c.getStrings("roots") == (std::vector<std::string>{"/x", "/y"}));
    FV_CHECK(c.setFromCommandLine("roots", "[\"/p\"]", "--set"));
    FV_CHECK(c.getStrings("roots") == (std::vector<std::string>{"/p"}));
    const std::string d = c.describe();
    FV_CHECK(d.find("files.open = 64   # command line --open-files") != std::string::npos);
    FV_CHECK(toml::parse(d).size() > 0);   // --print-config output is itself TOML
}

void testBrokenFile() {
    const Locations l = locations("broken");
    write(l.user / "test.toml", "name = \n");
    Config c(schema());
    c.load(l);
    FV_CHECK(c.problems().size() == 1);
    FV_CHECK(c.getString("name").empty());
    FV_CHECK(!c.saveUser({{"name", Value(std::string("x"))}}).empty());   // not overwritten
    Config missing(schema());
    missing.load(l, tempDir() / "broken" / "no-such.toml");
    FV_CHECK(missing.problems().size() == 2);   // the broken file and the missing --config
}

void testSave() {
    const Locations l = locations("save");
    write(l.system[0] / "test.toml", "files.open = 8\n");
    write(l.user / "test.toml", "# mine\nother = 5\n[files]\nopen = 12\n");
    Config c(schema());
    c.load(l);
    // Back to the system's value: removed from the user's file. A new value: written.
    const std::string error = c.saveUser({{"files.open", Value(std::int64_t(8))},
                                          {"files.memory_mb", Value(std::int64_t(99))},
                                          {"name", Value(std::string("q\"uote"))},
                                          {"roots", Value(std::vector<std::string>{"/r"})}});
    FV_CHECK(error.empty());
    const toml::table t = toml::parse_file((l.user / "test.toml").string());
    FV_CHECK(!t.at_path("files.open"));
    FV_CHECK(t.at_path("files.memory_mb").value<std::int64_t>() == 99);
    FV_CHECK(t.at_path("name").value<std::string>() == "q\"uote");
    FV_CHECK(t.at_path("other").value<std::int64_t>() == 5);   // unknown keys are kept
    FV_CHECK(c.getInt("files.memory_mb") == 99);
    FV_CHECK(c.getInt("files.open") == 8);
    Config again(schema());
    again.load(l);
    FV_CHECK(again.getInt("files.memory_mb") == 99);
    FV_CHECK(again.getString("name") == "q\"uote");
    FV_CHECK(again.getStrings("roots") == std::vector<std::string>{"/r"});
}

/// Decimal keys keep to their range too, from a file and from a variable.
void testDoubleRange() {
    const Locations l = locations("range");
    write(l.user / "test.toml", "share = 0.05\n");
    setVariable("FVTEST_SHARE", "300");
    Config c(schema());
    c.load(l);
    setVariable("FVTEST_SHARE", nullptr);
    FV_CHECK(c.problems().size() == 2);
    FV_CHECK(c.getDouble("share") == 20.0);
    write(l.user / "test.toml", "share = 0.5\n");
    Config ok(schema());
    ok.load(l);
    FV_CHECK(ok.problems().empty() && ok.getDouble("share") == 0.5);
}

} // namespace

int main() {
    fv::test::run("layers", testLayers);
    fv::test::run("broken file", testBrokenFile);
    fv::test::run("save", testSave);
    fv::test::run("decimal ranges", testDoubleRange);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
