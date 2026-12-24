#include "Files.hpp"

#include "../core/Csv.hpp"

#include <asp/fs/fs.hpp>  // asp::fs::remove (Geode's public headers only pull in asp/fs/Path.hpp)

#include <algorithm>
#include <cctype>
#include <ctime>

namespace apf::files {

namespace {

asp::fs::Path ensureDir(char const* name) {
    asp::fs::Path dir = geode::Mod::get()->getSaveDir() / name;
    (void)geode::utils::file::createDirectoryAll(dir);
    return dir;
}

std::string lowered(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

IoResult failure(std::string msg) {
    IoResult r;
    r.ok = false;
    r.message = std::move(msg);
    return r;
}

IoResult success(std::string msg) {
    IoResult r;
    r.ok = true;
    r.message = std::move(msg);
    return r;
}

std::string baseName(std::string const& path) {
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

IoResult loadFrom(asp::fs::Path const& dir, std::string const& rawName, pf::Macro& out) {
    std::string name = sanitize(rawName);
    if (name.empty()) return failure("Pick a macro first.");
    std::string text;
    IoResult rd = readText(dir / (name + ".csv"), text);
    if (!rd.ok) return rd;
    pf::CsvImportResult parsed = pf::macroFromCsv(text);
    if (!parsed.ok) return failure("Could not read " + name + ": " + parsed.error);
    out = std::move(parsed.macro);
    if (out.name.empty()) out.name = name;
    IoResult r = success("Loaded " + name + " (" + std::to_string(out.pressCount()) + " clicks)");
    r.warnings = std::move(parsed.warnings);
    return r;
}

}  // namespace

asp::fs::Path macrosDir() { return ensureDir("macros"); }
asp::fs::Path exportsDir() { return ensureDir("exports"); }
asp::fs::Path importsDir() { return ensureDir("imports"); }
asp::fs::Path debugDir() { return ensureDir("debug"); }

std::string sanitize(std::string const& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' ||
                    c == '.' || c == '_' || c == '-';
        out.push_back(keep ? static_cast<char>(c) : '_');
    }
    // no leading/trailing spaces or dots (Windows does not allow them)
    size_t b = out.find_first_not_of(" .");
    if (b == std::string::npos) return {};
    size_t e = out.find_last_not_of(" .");
    out = out.substr(b, e - b + 1);
    if (out.size() > 60) out.resize(60);
    return out;
}

std::string timestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tmv);
    return buf;
}

std::vector<std::string> listCsv(asp::fs::Path const& dir) {
    std::vector<std::string> names;
    auto res = geode::utils::file::readDirectory(dir);
    if (res.isErr()) return names;
    for (auto const& entry : res.unwrap()) {
        std::string base = baseName(entry.string());
        if (base.size() > 4 && lowered(base.substr(base.size() - 4)) == ".csv") {
            names.push_back(base.substr(0, base.size() - 4));
        }
    }
    std::sort(names.begin(), names.end(), [](std::string const& a, std::string const& b) {
        std::string la = lowered(a), lb = lowered(b);
        return la != lb ? la < lb : a < b;
    });
    return names;
}

IoResult writeText(asp::fs::Path const& file, std::string const& text) {
    auto res = geode::utils::file::writeStringSafe(file, text);
    if (res.isErr()) return failure(fmt::format("Could not write {}: {}", file.string(), res.unwrapErr()));
    return success("Wrote " + file.string());
}

IoResult readText(asp::fs::Path const& file, std::string& out) {
    auto res = geode::utils::file::readString(file);
    if (res.isErr()) return failure(fmt::format("Could not read {}: {}", file.string(), res.unwrapErr()));
    out = res.unwrap();
    return success("Read " + file.string());
}

IoResult saveMacro(pf::Macro const& macro, std::string const& rawName) {
    std::string name = sanitize(rawName);
    if (name.empty()) return failure("Please type a name for the macro.");
    pf::Macro copy = macro;
    copy.name = name;
    IoResult w = writeText(macrosDir() / (name + ".csv"), pf::macroToCsv(copy, pf::MacroCsvStyle::Actions));
    if (!w.ok) return w;
    return success("Saved \"" + name + "\" (" + std::to_string(macro.pressCount()) + " clicks)");
}

IoResult loadMacro(std::string const& name, pf::Macro& out) { return loadFrom(macrosDir(), name, out); }

IoResult importMacro(std::string const& name, pf::Macro& out) { return loadFrom(importsDir(), name, out); }

IoResult removeMacro(std::string const& rawName) {
    std::string name = sanitize(rawName);
    if (name.empty()) return failure("Pick a macro first.");
    auto res = asp::fs::remove(macrosDir() / (name + ".csv"));
    if (!res) return failure(fmt::format("Could not delete \"{}\": {}", name, res.unwrapErr()));
    return success("Deleted \"" + name + "\"");
}

IoResult exportMacro(pf::Macro const& macro, std::string const& rawName) {
    std::string name = sanitize(rawName);
    if (name.empty()) name = "macro";
    pf::Macro copy = macro;
    copy.name = name;
    IoResult a = writeText(exportsDir() / (name + "_actions.csv"), pf::macroToCsv(copy, pf::MacroCsvStyle::Actions));
    if (!a.ok) return a;
    IoResult c = writeText(exportsDir() / (name + "_clicks.csv"), pf::macroToCsv(copy, pf::MacroCsvStyle::Spans));
    if (!c.ok) return c;
    return success("Exported " + name + "_actions.csv and " + name + "_clicks.csv");
}

void openFolder(asp::fs::Path const& dir) {
    (void)geode::utils::file::openFolder(dir);
}

}  // namespace apf::files
