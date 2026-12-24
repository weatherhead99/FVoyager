#pragma once

// The command-line side of fv::config (docs/DESIGN.md §10, Configuration):
// the options every program shares (--config, --set, --print-config) on a
// CLI11 parser, and loading the configuration after parsing. Header-only, so
// only the programs link CLI11 (fv::cli11), not fvcore.

#include "fv/core/Config.h"

#include <CLI/CLI.hpp>

#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace fv::config {

struct CliOptions {
    std::string configFile;
    std::vector<std::string> sets;
    bool printConfig = false;
    /// Options that set a key: the option, the key, and its text (when given).
    struct Mapped {
        CLI::Option* option;
        std::string key;
        std::string text;
    };
    std::vector<Mapped*> mapped;
    std::vector<std::unique_ptr<Mapped>> storage;
};

/// Adds --config, --set and --print-config. handleParseError() puts the
/// configuration's keys, variables and files after --help.
inline void addConfigOptions(CLI::App& app, CliOptions& o, const Config& config) {
    app.add_option("--config", o.configFile,
                   "a TOML file read after the system and user files (also $" + config.schema().configEnvName() + ")")
        ->type_name("FILE");
    app.add_option("--set", o.sets, "set a configuration key; repeat for several (see Keys below)")
        ->type_name("KEY=VALUE")
        ->allow_extra_args(false);
    app.add_flag("--print-config", o.printConfig, "print every key's value and where it came from, and exit");
    (void)config;
}

/// For a CLI::ParseError from app.parse(): prints help (with the
/// configuration's keys after it, kept as written) or the mistake. Returns
/// the exit code: 0 for --help and --version, 2 for a mistake.
inline int handleParseError(CLI::App& app, const CLI::ParseError& e, const Config& config) {
    if (dynamic_cast<const CLI::CallForHelp*>(&e) || dynamic_cast<const CLI::CallForAllHelp*>(&e)) {
        std::cout << app.help() << "\n" << config.helpText();
        return 0;
    }
    return app.exit(e) == 0 ? 0 : 2;
}

/// An option whose value sets `key` (checked as the key's type).
inline CLI::Option* addKeyOption(CLI::App& app, CliOptions& o, const std::string& flag, const std::string& key,
                                 const std::string& help, const std::string& typeName) {
    auto m = std::make_unique<CliOptions::Mapped>();
    m->key = key;
    m->option = app.add_option(flag, m->text, help + " (key " + key + ")")->type_name(typeName);
    o.mapped.push_back(m.get());
    o.storage.push_back(std::move(m));
    return o.mapped.back()->option;
}

/// After parsing: reads the files and the environment, then applies the
/// mapped options and --set. Command-line mistakes are printed and give
/// false (exit 2); problems in files and variables are printed as warnings.
inline bool loadConfig(Config& config, const CliOptions& o, const Locations& locations = Locations::platform()) {
    config.load(locations, o.configFile);
    bool ok = true;
    for (const CliOptions::Mapped* m : o.mapped)
        if (m->option->count()) ok = config.setFromCommandLine(m->key, m->text, m->option->get_name()) && ok;
    for (const std::string& s : o.sets) {
        const std::size_t eq = s.find('=');
        if (eq == std::string::npos || eq == 0) {
            std::cerr << config.schema().program << ": --set needs KEY=VALUE, not \"" << s << "\"\n";
            ok = false;
            continue;
        }
        ok = config.setFromCommandLine(s.substr(0, eq), s.substr(eq + 1), "--set " + s.substr(0, eq)) && ok;
    }
    for (const Problem& p : config.problems()) {
        std::cerr << config.schema().program << ": ";
        if (p.origin.source == Source::CommandLine) {
            std::cerr << p.message << "\n";
            continue;
        }
        std::cerr << "warning: ";
        if (!p.origin.file.empty()) std::cerr << p.origin.file.string() << ": ";
        std::cerr << p.message << " (ignored)\n";
    }
    return ok;
}

} // namespace fv::config
