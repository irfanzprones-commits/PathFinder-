// Everything the mod puts on disk: the macro library, CSV exports/imports and the debug tables.
// All folders live in the mod's save directory.
#pragma once

#include <Geode/Geode.hpp>

#include "../core/Macro.hpp"

#include <string>
#include <vector>

namespace apf::files {

struct IoResult {
    bool ok = false;
    std::string message;                // what happened / what went wrong
    std::vector<std::string> warnings;  // import: skipped rows and so on
};

asp::fs::Path macrosDir();   // the library (Actions CSV, one file per macro)
asp::fs::Path exportsDir();  // exports for other tools / spreadsheets
asp::fs::Path importsDir();  // drop CSV files here to import them
asp::fs::Path debugDir();    // search / trace tables written after every generate or verify job

// Letters, digits, space, '.', '_' and '-' only; everything else becomes '_'.
std::string sanitize(std::string const& raw);
// 20261218-153042
std::string timestamp();

// File names without the ".csv" extension, sorted case-insensitively.
std::vector<std::string> listCsv(asp::fs::Path const& dir);

IoResult writeText(asp::fs::Path const& file, std::string const& text);
IoResult readText(asp::fs::Path const& file, std::string& out);

IoResult saveMacro(pf::Macro const& macro, std::string const& name);
IoResult loadMacro(std::string const& name, pf::Macro& out);    // from the library
IoResult importMacro(std::string const& name, pf::Macro& out);  // from the imports folder
IoResult removeMacro(std::string const& name);
// exports/<name>_actions.csv (press/release rows) and exports/<name>_clicks.csv (one row per click)
IoResult exportMacro(pf::Macro const& macro, std::string const& name);

void openFolder(asp::fs::Path const& dir);

}  // namespace apf::files
