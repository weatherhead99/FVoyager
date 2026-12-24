#pragma once

// The viewer's configuration (docs/DESIGN.md §10, Configuration): the
// preferences of File ▸ Settings as keys of fvoyager.toml, also settable by
// FVOYAGER_* environment variables and on the command line. Window layout
// and other state the program keeps for itself stay in QSettings.

#include "fv/core/Config.h"

#include <QString>

namespace fv::app {

/// The viewer's keys.
fv::config::Schema viewerSchema();

/// The configuration of this run: main() loads it before the window starts.
fv::config::Config& appConfig();

/// Moves preferences saved by earlier versions in QSettings into the user's
/// fvoyager.toml (if it does not exist yet), then removes them from
/// QSettings. Needs QApplication's organisation and application names.
/// Returns an error message, empty if all went well.
QString migrateOldSettings();

} // namespace fv::app
