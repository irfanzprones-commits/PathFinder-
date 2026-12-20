#include "Csv.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace pf {

namespace csv {

std::string quote(std::string_view f) {
    bool need = false;
    for (char c : f) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') {
            need = true;
            break;
        }
    }
    if (!f.empty() && (f.front() == ' ' || f.back() == ' ')) need = true;
    if (!need) return std::string(f);
    std::string out = "\"";
    for (char c : f) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += '"';
    return out;
}

std::vector<std::string> splitLine(std::string_view line) {
    std::vector<std::string> cells;
    std::string cur;
    bool inQuotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur += '"';
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                cur += c;
            }
        } else if (c == '"' && cur.empty()) {
            inQuotes = true;
        } else if (c == ',') {
            cells.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    cells.push_back(cur);
    return cells;
}

std::string num(double v, int decimals) {
    if (!std::isfinite(v)) return "";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

}  // namespace csv

namespace {

std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Non-negative whole number ("12", "12.0", " 12 ").  Excel likes to turn 12 into 12.0.
bool parseU32(std::string const& raw, uint32_t& out) {
    std::string s = trim(raw);
    if (s.empty()) return false;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0') return false;
    if (!(v >= 0.0) || v > 4294967294.0) return false;
    if (std::floor(v) != v) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool parseButton(std::string const& raw, Button& out) {
    std::string s = lower(trim(raw));
    if (s.empty() || s == "jump" || s == "j" || s == "1" || s == "click" || s == "tap" ||
        s == "primary" || s == "space") {
        out = Button::Jump;
        return true;
    }
    if (s == "left" || s == "l" || s == "2") {
        out = Button::Left;
        return true;
    }
    if (s == "right" || s == "r" || s == "3") {
        out = Button::Right;
        return true;
    }
    return false;
}

bool parseBool(std::string const& raw, bool& out) {
    std::string s = lower(trim(raw));
    if (s == "1" || s == "true" || s == "yes" || s == "y" || s == "down" || s == "press" ||
        s == "pressed" || s == "push" || s == "on" || s == "hold" || s == "held" || s == "1.0") {
        out = true;
        return true;
    }
    if (s.empty() || s == "0" || s == "false" || s == "no" || s == "n" || s == "up" ||
        s == "release" || s == "released" || s == "off" || s == "0.0") {
        out = false;
        return true;
    }
    return false;
}

enum Col { kFrame, kSub, kButton, kDown, kP2, kStart, kLength, kEnd, kStartSub, kEndSub, kColCount };

int roleOf(std::string const& name) {
    std::string n = lower(trim(name));
    if (n == "frame" || n == "f" || n == "tick" || n == "step") return kFrame;
    if (n == "sub" || n == "substep" || n == "sub_step") return kSub;
    if (n == "button" || n == "btn" || n == "key" || n == "input") return kButton;
    if (n == "down" || n == "pressed" || n == "state" || n == "action" || n == "event" ||
        n == "press")
        return kDown;
    if (n == "player2" || n == "p2" || n == "second" || n == "isplayer2" || n == "player_2")
        return kP2;
    if (n == "start" || n == "press_frame" || n == "from") return kStart;
    if (n == "length" || n == "len" || n == "duration" || n == "frames" || n == "hold_frames")
        return kLength;
    if (n == "end" || n == "release" || n == "release_frame" || n == "stop" || n == "to")
        return kEnd;
    if (n == "start_sub") return kStartSub;
    if (n == "end_sub") return kEndSub;
    return -1;
}

void applyMeta(std::string const& line, Macro& m) {
    std::string body = trim(std::string_view(line).substr(1));
    size_t cut = body.find_first_of(",=:");
    if (cut == std::string::npos) return;
    std::string key = lower(trim(std::string_view(body).substr(0, cut)));
    std::string value = trim(std::string_view(body).substr(cut + 1));
    // Spreadsheets pad short rows with commas
    while (!value.empty() && (value.back() == ',' || value.back() == ' ')) value.pop_back();
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        auto cells = csv::splitLine(value);
        if (!cells.empty()) value = cells[0];
    }

    if (key == "name") m.name = value;
    else if (key == "level" || key == "level_name" || key == "levelname") m.levelName = value;
    else if (key == "level_id" || key == "levelid" || key == "id") m.levelId = std::atoll(value.c_str());
    else if (key == "author") m.author = value;
    else if (key == "notes") m.notes = value;
    else if (key == "tps" || key == "fps") {
        double v = std::atof(value.c_str());
        if (v > 0.0) m.tps = v;
    } else if (key == "seed") {
        m.seed = std::strtoull(value.c_str(), nullptr, 10);
    } else if (key == "platformer") {
        bool b = false;
        if (parseBool(value, b)) m.platformer = b;
    }
}

// Metadata lives on single "# key,value" lines, so line breaks inside a value become spaces.
std::string oneLine(std::string s) {
    for (auto& c : s)
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return s;
}

}  // namespace

std::string macroToCsv(Macro const& m, MacroCsvStyle style) {
    std::string out;
    out += "# pathfinder-macro,1\n";
    if (!m.name.empty()) out += "# name," + csv::quote(oneLine(m.name)) + "\n";
    if (!m.levelName.empty()) out += "# level," + csv::quote(oneLine(m.levelName)) + "\n";
    if (m.levelId != 0) out += "# level_id," + std::to_string(m.levelId) + "\n";
    if (!m.author.empty()) out += "# author," + csv::quote(oneLine(m.author)) + "\n";
    out += "# tps," + csv::num(m.tps, 3) + "\n";
    if (m.seed != 0) out += "# seed," + std::to_string(m.seed) + "\n";
    out += std::string("# platformer,") + (m.platformer ? "1" : "0") + "\n";
    if (!m.notes.empty()) out += "# notes," + csv::quote(oneLine(m.notes)) + "\n";

    if (style == MacroCsvStyle::Actions) {
        out += "frame,sub,button,down,player2\n";
        for (auto const& a : m.actions()) {
            out += std::to_string(a.frame) + "," + std::to_string(a.sub) + "," + buttonName(a.button) +
                   "," + (a.down ? "1" : "0") + "," + (a.player2 ? "1" : "0") + "\n";
        }
    } else {
        out += "start,length,end,button,player2,start_sub,end_sub\n";
        for (auto const& s : m.spans()) {
            out += std::to_string(s.start) + ",";
            if (s.open()) {
                out += ",,";  // empty length and end = held until the end of the macro
            } else {
                out += std::to_string(s.length()) + "," + std::to_string(s.end) + ",";
            }
            out += std::string(buttonName(s.button)) + "," + (s.player2 ? "1" : "0") + "," +
                   std::to_string(s.startSub) + "," + std::to_string(s.endSub) + "\n";
        }
    }
    return out;
}

CsvImportResult macroFromCsv(std::string_view text) {
    CsvImportResult res;

    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);

    int col[kColCount];
    std::fill(std::begin(col), std::end(col), -1);
    bool headerSeen = false;
    bool spansMode = false;
    size_t errors = 0;

    std::vector<Action> actions;
    std::vector<Span> spans;

    auto warn = [&](size_t lineNo, std::string const& msg) {
        ++errors;
        if (res.warnings.size() < 60)
            res.warnings.push_back("line " + std::to_string(lineNo) + ": " + msg);
    };

    size_t pos = 0;
    size_t lineNo = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string_view raw = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
        ++lineNo;

        std::string line = trim(raw);
        if (line.empty()) continue;
        if (line[0] == '#') {
            applyMeta(line, res.macro);
            continue;
        }
        if (errors > 200) {
            res.error = "Too many malformed rows - is this really a macro CSV?";
            return res;
        }

        auto cells = csv::splitLine(line);

        if (!headerSeen) {
            headerSeen = true;
            uint32_t probe = 0;
            bool firstIsNumber = !cells.empty() && parseU32(cells[0], probe);
            if (!firstIsNumber) {
                for (size_t i = 0; i < cells.size(); ++i) {
                    int role = roleOf(cells[i]);
                    if (role >= 0 && col[role] < 0) col[role] = static_cast<int>(i);
                }
                spansMode = col[kStart] >= 0;
                if (spansMode) {
                    if (col[kLength] < 0 && col[kEnd] < 0) {
                        res.error = "Header has a 'start' column but neither 'length' nor 'end'";
                        return res;
                    }
                } else if (col[kFrame] < 0 || col[kDown] < 0) {
                    res.error = "Header must contain 'frame' and 'down' (or 'start' and 'length'/'end')";
                    return res;
                }
                continue;
            }
            // header-less: frame,button,down[,player2]  /  frame,down
            col[kFrame] = 0;
            if (cells.size() >= 3) {
                col[kButton] = 1;
                col[kDown] = 2;
                if (cells.size() >= 4) col[kP2] = 3;
            } else {
                col[kDown] = 1;
            }
        }

        auto cell = [&](int role) -> std::string {
            int i = col[role];
            if (i < 0 || static_cast<size_t>(i) >= cells.size()) return std::string();
            return cells[static_cast<size_t>(i)];
        };

        Button b = Button::Jump;
        if (col[kButton] >= 0 && !parseButton(cell(kButton), b)) {
            warn(lineNo, "unknown button '" + trim(cell(kButton)) + "' (skipped)");
            continue;
        }
        bool p2 = false;
        if (col[kP2] >= 0 && !parseBool(cell(kP2), p2)) {
            warn(lineNo, "bad player2 value '" + trim(cell(kP2)) + "' (skipped)");
            continue;
        }

        if (spansMode) {
            Span s;
            if (!parseU32(cell(kStart), s.start)) {
                warn(lineNo, "bad start frame '" + trim(cell(kStart)) + "' (skipped)");
                continue;
            }
            s.button = b;
            s.player2 = p2;
            uint32_t len = 0, end = 0;
            std::string endText = lower(trim(cell(kEnd)));
            std::string lenText = trim(cell(kLength));
            if (col[kLength] >= 0 && !lenText.empty() && parseU32(lenText, len)) {
                s.end = s.start + std::max<uint32_t>(len, 1);
            } else if (col[kEnd] >= 0 && !endText.empty() && parseU32(endText, end)) {
                s.end = end;
            } else if ((col[kEnd] >= 0 || col[kLength] >= 0) &&
                       (endText.empty() || endText == "open" || endText == "hold" || endText == "-1") &&
                       lenText.empty()) {
                s.end = kOpenEnd;
            } else {
                warn(lineNo, "bad length/end (skipped)");
                continue;
            }
            if (!s.open() && s.end <= s.start) {
                warn(lineNo, "release is not after the press (skipped)");
                continue;
            }
            uint32_t sub = 0;
            if (col[kStartSub] >= 0 && parseU32(cell(kStartSub), sub)) s.startSub = sub ? 1 : 0;
            if (col[kEndSub] >= 0 && parseU32(cell(kEndSub), sub)) s.endSub = sub ? 1 : 0;
            spans.push_back(s);
        } else {
            Action a;
            if (!parseU32(cell(kFrame), a.frame)) {
                warn(lineNo, "bad frame '" + trim(cell(kFrame)) + "' (skipped)");
                continue;
            }
            if (!parseBool(cell(kDown), a.down)) {
                warn(lineNo, "bad down/up value '" + trim(cell(kDown)) + "' (skipped)");
                continue;
            }
            uint32_t sub = 0;
            if (col[kSub] >= 0 && !cell(kSub).empty() && parseU32(cell(kSub), sub)) a.sub = sub ? 1 : 0;
            a.button = b;
            a.player2 = p2;
            actions.push_back(a);
        }
    }

    if (!headerSeen) {
        res.error = "The file is empty";
        return res;
    }

    res.spansFormat = spansMode;
    if (spansMode) {
        res.macro.setSpans(std::move(spans));
    } else {
        size_t dropped = res.macro.setActions(std::move(actions));
        if (dropped > 0)
            res.warnings.push_back(std::to_string(dropped) +
                                   " redundant event(s) ignored (press while already held / release while not held)");
    }
    res.ok = true;
    return res;
}

std::string traceToCsv(std::vector<Obs> const& trace) {
    std::string out =
        "frame,x,y,y_vel,percent,mode,flipped,on_ground,dual,speed,size,held,dead,completed\n";
    out.reserve(out.size() + trace.size() * 96);
    for (auto const& o : trace) {
        out += std::to_string(o.frame) + "," + csv::num(o.x, 4) + "," + csv::num(o.y, 4) + "," +
               csv::num(o.yVel, 5) + "," + csv::num(o.percent, 3) + "," + modeName(o.mode) + "," +
               (o.flipped ? "1" : "0") + "," + (o.onGround ? "1" : "0") + "," + (o.dual ? "1" : "0") +
               "," + csv::num(o.speed, 4) + "," + csv::num(o.size, 3) + "," +
               std::to_string(static_cast<int>(o.held)) + "," + (o.dead ? "1" : "0") + "," +
               (o.completed ? "1" : "0") + "\n";
    }
    return out;
}

}  // namespace pf
