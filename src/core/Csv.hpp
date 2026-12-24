// CSV import/export for macros plus the generic helpers the debug tables use.
#pragma once

#include "Macro.hpp"
#include "Types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace pf {

namespace csv {

// Quotes a field only when it needs it (comma, quote, CR/LF, leading/trailing space).
std::string quote(std::string_view field);
// Splits one CSV record (RFC 4180 quoting, "" escapes a quote).
std::vector<std::string> splitLine(std::string_view line);
std::string num(double v, int decimals = 4);

}  // namespace csv

enum class MacroCsvStyle {
    Actions,  // one row per press/release: frame,sub,button,down,player2
    Spans     // one row per click: start,length,end,button,player2,...
};

std::string macroToCsv(Macro const& macro, MacroCsvStyle style = MacroCsvStyle::Actions);

struct CsvImportResult {
    bool ok = false;
    std::string error;                  // set when !ok
    std::vector<std::string> warnings;  // skipped rows, dropped redundant events, ...
    Macro macro;
    bool spansFormat = false;
};

// Accepts both layouts, with or without header/metadata lines, comma separated.
CsvImportResult macroFromCsv(std::string_view text);

// One row per simulated frame (what the replay / verification pass observed).
std::string traceToCsv(std::vector<Obs> const& trace);

}  // namespace pf
