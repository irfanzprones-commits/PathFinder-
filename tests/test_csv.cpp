#include "Csv.hpp"
#include "TestUtil.hpp"

#include <cmath>
#include <limits>

using namespace pf;

namespace {

Action A(uint32_t frame, bool down, Button b = Button::Jump, bool p2 = false, uint8_t sub = 0) {
    Action a;
    a.frame = frame;
    a.sub = sub;
    a.button = b;
    a.down = down;
    a.player2 = p2;
    return a;
}

Macro sample() {
    Macro m;
    m.name = "Stereo, \"Madness\"";
    m.levelName = "Back On Track";
    m.levelId = 123456;
    m.author = "me";
    m.notes = "line one\nline two, with comma";
    m.tps = 240;
    m.seed = 987654321ULL;
    m.setActions({A(10, true), A(15, false), A(30, true, Button::Right, true), A(31, true, Button::Jump, false, 1),
                  A(40, false, Button::Right, true), A(50, false, Button::Jump, false, 1)});
    return m;
}

}  // namespace

TEST(csv_quote_and_split_roundtrip) {
    for (std::string s : {std::string("plain"), std::string("a,b"), std::string("say \"hi\""), std::string(" padded "),
                          std::string(""), std::string("x\"\"y,\"z")}) {
        auto cells = csv::splitLine(csv::quote(s) + ",tail");
        CHECK_EQ(cells.size(), 2u);
        CHECK_EQ(cells[0], s);
        CHECK_EQ(cells[1], std::string("tail"));
    }
    auto c = csv::splitLine("a,\"b,c\",\"d\"\"e\",");
    CHECK_EQ(c.size(), 4u);
    CHECK_EQ(c[1], std::string("b,c"));
    CHECK_EQ(c[2], std::string("d\"e"));
    CHECK_EQ(c[3], std::string(""));
}

TEST(csv_num_formatting) {
    CHECK_EQ(csv::num(1.5, 2), std::string("1.50"));
    CHECK_EQ(csv::num(-0.25, 2), std::string("-0.25"));
    CHECK_EQ(csv::num(std::numeric_limits<double>::infinity(), 3), std::string(""));
    CHECK_EQ(csv::num(std::nan(""), 3), std::string(""));
}

TEST(csv_actions_roundtrip_keeps_everything) {
    Macro m = sample();
    std::string text = macroToCsv(m, MacroCsvStyle::Actions);
    CHECK_CONTAINS(text, "frame,sub,button,down,player2");
    CHECK_CONTAINS(text, "# pathfinder-macro,1");

    CsvImportResult r = macroFromCsv(text);
    CHECK(r.ok);
    CHECK(!r.spansFormat);
    CHECK(r.macro.actions() == m.actions());
    CHECK_EQ(r.macro.name, m.name);
    CHECK_EQ(r.macro.levelName, m.levelName);
    CHECK_EQ(r.macro.levelId, m.levelId);
    CHECK_EQ(r.macro.author, m.author);
    CHECK_EQ(r.macro.tps, 240.0);
    CHECK_EQ(r.macro.seed, m.seed);
    CHECK_EQ(r.macro.notes, std::string("line one line two, with comma"));  // newline became a space
    CHECK(r.warnings.empty());
}

TEST(csv_spans_roundtrip_with_open_hold) {
    Macro m;
    m.setActions({A(10, true), A(15, false), A(30, true, Button::Left), A(31, true, Button::Jump, true),
                  A(40, false, Button::Jump, true)});
    std::string text = macroToCsv(m, MacroCsvStyle::Spans);
    CHECK_CONTAINS(text, "start,length,end,button,player2,start_sub,end_sub");
    CsvImportResult r = macroFromCsv(text);
    CHECK(r.ok);
    CHECK(r.spansFormat);
    CHECK(r.macro.actions() == m.actions());
}

TEST(csv_import_is_tolerant) {
    // BOM + CRLF + Excel style numbers + padded cells + comment lines + blank lines
    std::string text = "\xEF\xBB\xBF# made by hand\r\nFrame, Button ,Pressed\r\n\r\n10.0,jump,1\r\n 15 , Jump , 0 \r\n20,JUMP,true\r\n25,jump,false,\r\n";
    CsvImportResult r = macroFromCsv(text);
    CHECK(r.ok);
    CHECK_EQ(r.macro.size(), 4u);
    CHECK_EQ(r.macro.actions()[0].frame, 10u);
    CHECK_EQ(r.macro.actions()[3].frame, 25u);
    CHECK(!r.macro.actions()[3].down);
}

TEST(csv_import_headerless_forms) {
    {
        CsvImportResult r = macroFromCsv("10,1\n15,0\n");
        CHECK(r.ok);
        CHECK_EQ(r.macro.size(), 2u);
    }
    {
        CsvImportResult r = macroFromCsv("10,jump,1\n12,right,1\n15,jump,0\n16,right,0\n");
        CHECK(r.ok);
        CHECK_EQ(r.macro.size(), 4u);
        CHECK(r.macro.actions()[1].button == Button::Right);
    }
    {
        CsvImportResult r = macroFromCsv("10,jump,1,1\n15,jump,0,1\n");
        CHECK(r.ok);
        CHECK(r.macro.actions()[0].player2);
    }
}

TEST(csv_import_spans_variants) {
    {
        CsvImportResult r = macroFromCsv("start,length\n10,5\n30,4\n");
        CHECK(r.ok);
        CHECK(r.spansFormat);
        CHECK_EQ(r.macro.size(), 4u);
        CHECK_EQ(r.macro.actions()[1].frame, 15u);
    }
    {
        CsvImportResult r = macroFromCsv("start,end,button\n10,15,left\n20,,jump\n");
        CHECK(r.ok);
        CHECK_EQ(r.macro.spans().size(), 2u);
        CHECK(r.macro.spans()[1].open());
    }
    {
        CsvImportResult r = macroFromCsv("start,length\n10,0\n");  // zero length -> one frame
        CHECK(r.ok);
        CHECK_EQ(r.macro.spans()[0].length(), 1u);
    }
}

TEST(csv_import_reports_bad_rows_without_failing) {
    CsvImportResult r = macroFromCsv("frame,button,down\n10,jump,1\nabc,jump,1\n12,banana,1\n13,jump,maybe\n15,jump,0\n");
    CHECK(r.ok);
    CHECK_EQ(r.macro.size(), 2u);
    CHECK_EQ(r.warnings.size(), 3u);
    CHECK_CONTAINS(r.warnings[0], "line 3");
}

TEST(csv_import_warns_about_redundant_events) {
    CsvImportResult r = macroFromCsv("frame,down\n10,1\n11,1\n15,0\n16,0\n");
    CHECK(r.ok);
    CHECK_EQ(r.macro.size(), 2u);
    CHECK(!r.warnings.empty());
    CHECK_CONTAINS(r.warnings.back(), "redundant");
}

TEST(csv_import_rejects_garbage) {
    CHECK(!macroFromCsv("").ok);
    CHECK(!macroFromCsv("   \n\n# only comments\n").ok);
    CsvImportResult r = macroFromCsv("name,age\nbob,3\n");
    CHECK(!r.ok);
    CHECK(!r.error.empty());
    CHECK(!macroFromCsv("start,colour\n10,red\n").ok);

    std::string many = "frame,down\n";
    for (int i = 0; i < 400; ++i) many += "zzz,1\n";
    CsvImportResult bad = macroFromCsv(many);
    CHECK(!bad.ok);
    CHECK_CONTAINS(bad.error, "Too many");
    CHECK(bad.warnings.size() <= 60u);
}

TEST(csv_import_metadata_variants) {
    CsvImportResult r = macroFromCsv("# name = My run\n# TPS: 60\n# platformer, yes\n# seed,42,,\nframe,down\n5,1\n9,0\n");
    CHECK(r.ok);
    CHECK_EQ(r.macro.name, std::string("My run"));
    CHECK_EQ(r.macro.tps, 60.0);
    CHECK(r.macro.platformer);
    CHECK_EQ(r.macro.seed, 42ULL);
}

TEST(csv_trace_has_one_row_per_observation) {
    std::vector<Obs> trace(3);
    trace[0].frame = 1;
    trace[1].frame = 2;
    trace[2].frame = 3;
    trace[2].dead = true;
    trace[1].mode = 1;
    std::string csv = traceToCsv(trace);
    int lines = 0;
    for (char c : csv)
        if (c == '\n') ++lines;
    CHECK_EQ(lines, 4);
    CHECK_CONTAINS(csv, "frame,x,y,y_vel,percent,mode");
    CHECK_CONTAINS(csv, ",ship,");
}
