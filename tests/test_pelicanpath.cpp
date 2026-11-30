#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "PelicanPath.hh"

using namespace fdp;

TEST_CASE("tree file names follow treeshr's generate_fullpath") {
    CHECK(TreeFileName("efit01", 190000, kTreeFile) == "efit01_190000.tree");
    CHECK(TreeFileName("EFIT01", 190000, kNciFile) == "efit01_190000.characteristics");
    CHECK(TreeFileName("d3d", 42, kDataFile) == "d3d_042.datafile");
    CHECK(TreeFileName("d3d", 999, kTreeFile) == "d3d_999.tree");
    CHECK(TreeFileName("d3d", 1000, kTreeFile) == "d3d_1000.tree");
    CHECK(TreeFileName("d3d", -1, kTreeFile) == "d3d_model.tree");
    CHECK(TreeFileName("d3d", 0, kTreeFile) == "d3d_model.tree");
    CHECK(TreeFileName("d3d", 42, 4) == "");
    CHECK(TreeFileName("d3d", 42, 0) == "");
}

TEST_CASE("alternatives split on '|' and drop blanks") {
    const std::vector<std::string> a = SplitAlternatives(" /a/x | /b/x ||/c");
    REQUIRE(a.size() == 3);
    CHECK(a[0] == "/a/x");
    CHECK(a[1] == "/b/x");
    CHECK(a[2] == "/c");
    CHECK(SplitAlternatives("/only").size() == 1);
    CHECK(SplitAlternatives("").empty());
}

TEST_CASE("joining never doubles or drops the slash") {
    CHECK(JoinPath("/a/b", "f.tree") == "/a/b/f.tree");
    CHECK(JoinPath("/a/b/", "f.tree") == "/a/b/f.tree");
}

TEST_CASE("without history, alternatives are tried in the order given") {
    AlternativeOrder o;
    const std::vector<size_t> v = o.Order("efit01", 3);
    REQUIRE(v.size() == 3);
    CHECK(v[0] == 0);
    CHECK(v[1] == 1);
    CHECK(v[2] == 2);
}

TEST_CASE("a tree's own last winner goes first") {
    AlternativeOrder o;
    o.Hit("efit01", 0);
    o.Hit("d3d", 2);
    CHECK(o.Order("efit01", 3)[0] == 0);
    CHECK(o.Order("d3d", 3)[0] == 2);
}

TEST_CASE("a tree with no history follows the most recent winner overall") {
    AlternativeOrder o;
    o.Hit("d3d", 2);
    const std::vector<size_t> v = o.Order("magnetics", 3);
    CHECK(v[0] == 2);
    CHECK(v[1] == 0);
    CHECK(v[2] == 1);
}

TEST_CASE("a remembered index beyond the list is ignored") {
    AlternativeOrder o;
    o.Hit("d3d", 5);
    const std::vector<size_t> v = o.Order("d3d", 2);
    REQUIRE(v.size() == 2);
    CHECK(v[0] == 0);
}

TEST_CASE("a tree's out-of-range history falls back to the overall winner") {
    AlternativeOrder o;
    o.Hit("d3d", 5);
    o.Hit("efit01", 1);
    const std::vector<size_t> v = o.Order("d3d", 2);
    REQUIRE(v.size() == 2);
    CHECK(v[0] == 1);
    CHECK(v[1] == 0);
}

TEST_CASE("no alternatives, no order") {
    CHECK(AlternativeOrder().Order("d3d", 0).empty());
}
