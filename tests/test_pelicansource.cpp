#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "PelicanSource.hh"

#include <cstdlib>
#include <string>

using namespace fdp;

namespace {
struct ScopedEnv {
    std::string name;
    bool had;
    std::string old;
    ScopedEnv(const char *n, const char *v) : name(n), had(false) {
        const char *cur = std::getenv(n);
        if (cur) { had = true; old = cur; }
        if (v) ::setenv(n, v, 1); else ::unsetenv(n);
    }
    ~ScopedEnv() {
        if (had) ::setenv(name.c_str(), old.c_str(), 1);
        else ::unsetenv(name.c_str());
    }
};
}  // namespace

TEST_CASE("the director endpoint is read from the well-known document") {
    CHECK(ParseDirectorEndpoint("{\"director_endpoint\": \"https://osdf-director.osg-htc.org\"}") ==
          "https://osdf-director.osg-htc.org");
    CHECK(ParseDirectorEndpoint("{\"a\":1,\"director_endpoint\":\"http://x:1/director/\"}") ==
          "http://x:1/director");
    CHECK(ParseDirectorEndpoint("{\"registry\":\"x\"}") == "");
}

TEST_CASE("a redirect's origin drops the path and the authz query") {
    CHECK(OriginOf("https://cache.example.org:8443/fdp-d3d/a.tree?authz=SECRET") ==
          "https://cache.example.org:8443");
    CHECK(OriginOf("http://127.0.0.1:5000") == "http://127.0.0.1:5000");
    CHECK(OriginOf("no-scheme/path") == "");
}

TEST_CASE("Content-Range totals") {
    CHECK(ContentRangeTotal("bytes 0-0/20992") == 20992);
    CHECK(ContentRangeTotal("bytes */5") == 5);
    CHECK(ContentRangeTotal("bytes 0-1/*") == -1);
    CHECK(ContentRangeTotal("") == -1);
}

TEST_CASE("https unless the test override asks for http") {
    {
        ScopedEnv e("FDP_PELICAN_SCHEME", 0);
        CHECK(PelicanScheme() == "https");
    }
    ScopedEnv e("FDP_PELICAN_SCHEME", "http");
    CHECK(PelicanScheme() == "http");
}

TEST_CASE("reading a file that was never opened fails cleanly") {
    PelicanSource src("127.0.0.1:1");
    std::string out, error;
    CHECK_FALSE(src.Read("/x", 0, 1, out, error));
    CHECK(error.find("unopened") != std::string::npos);
}

TEST_CASE("an unreachable federation is an error, not a missing file") {
    ScopedEnv e("FDP_PELICAN_SCHEME", "http");
    PelicanSource src("127.0.0.1:1");
    int64_t size = 0;
    std::string error;
    CHECK(src.Open("/ns/t_001.tree", size, error) == FileSource::kError);
    CHECK_FALSE(error.empty());
}
