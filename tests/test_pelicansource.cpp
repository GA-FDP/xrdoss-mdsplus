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

TEST_CASE("FDP_PELICAN_ORIGIN pins the server and drops any path") {
    {
        ScopedEnv e("FDP_PELICAN_ORIGIN", 0);
        CHECK(OriginOverride() == "");
    }
    ScopedEnv e("FDP_PELICAN_ORIGIN", "https://origin.example.org:8443/fdp-d3d");
    CHECK(OriginOverride() == "https://origin.example.org:8443");
}

TEST_CASE("FDP_PELICAN_ORIGIN without a scheme is an error, not ignored") {
    ScopedEnv e("FDP_PELICAN_ORIGIN", "origin.example.org:8443");
    CHECK(OriginOverride() == "origin.example.org:8443");
    PelicanSource src("127.0.0.1:1");
    int64_t size = 0;
    std::string error;
    CHECK(src.Open("/ns/t_001.tree", size, error) == FileSource::kError);
    CHECK(error.find("FDP_PELICAN_ORIGIN origin.example.org:8443 is not https") != std::string::npos);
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

TEST_CASE("cleartext http is allowed only for loopback federations") {
    CHECK(SchemeAllowed("https", "osg-htc.org:443"));
    CHECK(SchemeAllowed("https", "127.0.0.1:5000"));
    CHECK(SchemeAllowed("http", "127.0.0.1:5000"));
    CHECK(SchemeAllowed("http", "localhost"));
    CHECK(SchemeAllowed("http", "[::1]:80"));
    CHECK_FALSE(SchemeAllowed("http", "osg-htc.org:443"));
    CHECK_FALSE(SchemeAllowed("http", "127.0.0.1.evil.org"));
    CHECK_FALSE(SchemeAllowed("ftp", "127.0.0.1"));
    CHECK_FALSE(SchemeAllowed("file", "localhost"));
}

TEST_CASE("http against a non-loopback federation is refused before any request") {
    ScopedEnv e("FDP_PELICAN_SCHEME", "http");
    PelicanSource src("osg-htc.org:443");
    int64_t size = 0;
    std::string error;
    CHECK(src.Open("/ns/t_001.tree", size, error) == FileSource::kError);
    CHECK(error.find("https required") != std::string::npos);
}

TEST_CASE("Content-Range parsing rejects garbage and overflow") {
    CHECK(ContentRangeTotal("bytes 0-0/12abc") == -1);
    CHECK(ContentRangeTotal("bytes 0-0/99999999999999999999") == -1);
    CHECK(ContentRangeStart("bytes 5-9/20") == 5);
    CHECK(ContentRangeStart("bytes */5") == -1);
    CHECK(ContentRangeStart("") == -1);
}

TEST_CASE("OriginOf pins userinfo and bare-query behaviour") {
    CHECK(OriginOf("https://u@h:1/p?q") == "https://u@h:1");
    CHECK(OriginOf("https://h:8443?authz=x") == "https://h:8443");
}

TEST_CASE("host:port of an origin, and federations with extra URL parts") {
    CHECK(HostPortOf("https://cache.example.org:8443") == "cache.example.org:8443");
    CHECK(HostPortOf("http://[::1]:80") == "[::1]:80");
    CHECK(HostPortOf("nope") == "");
    CHECK_FALSE(SchemeAllowed("http", "127.0.0.1:80@evil.org"));
    CHECK_FALSE(SchemeAllowed("http", "localhost/x"));
    CHECK_FALSE(SchemeAllowed("http", "localhost?x"));
    CHECK_FALSE(SchemeAllowed("http", "localhost#x"));
    CHECK_FALSE(SchemeAllowed("https", "osg-htc.org/x"));
}
