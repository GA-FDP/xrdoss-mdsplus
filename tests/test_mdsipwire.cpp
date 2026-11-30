#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "MdsipWire.hh"

#include <string>

using namespace fdp::wire;

TEST_CASE("a request round-trips through Parse") {
    const int32_t args[2] = {5, 7};
    const std::string msg = Request(kClose, args, sizeof args, "body", 0, 9);
    Header h;
    std::string body;
    REQUIRE(Parse(msg, h, body));
    CHECK(h.msglen == 48 + 4);
    CHECK(h.descriptor_idx == kClose);
    CHECK(h.nargs == 0);
    CHECK(h.message_id == 9);
    CHECK(h.ndims == 2);
    CHECK(Arg<int32_t>(h, 4) == 7);
    CHECK(body == "body");
}

TEST_CASE("Parse rejects short and inconsistent messages") {
    Header h;
    std::string body;
    CHECK_FALSE(Parse(std::string(47, '\0'), h, body));
    std::string msg = Request(kClose, 0, 0, "");
    int32_t too_long = 4096;
    msg.replace(0, 4, reinterpret_cast<const char *>(&too_long), 4);
    CHECK_FALSE(Parse(msg, h, body));
}

TEST_CASE("the login reply announces version 3, no compression, same message id") {
    const std::string login = Request(0, 0, 0, "sammuli", 0, 4);
    Header req, rep;
    std::string body;
    REQUIRE(Parse(login, req, body));
    REQUIRE(Parse(LoginReply(req), rep, body));
    CHECK(rep.msglen == 48);
    CHECK(rep.status == 1);
    CHECK(rep.ndims == 1);
    CHECK(rep.dims[0] == kMdsipVersion);
    CHECK(rep.message_id == 4);
    CHECK(body.empty());
}

TEST_CASE("byte replies are DTYPE_B arrays, empty ones DTYPE_T scalars") {
    Header req, rep;
    std::string body;
    REQUIRE(Parse(Request(kReadX, 0, 0, ""), req, body));
    REQUIRE(Parse(Bytes(req, "abc"), rep, body));
    CHECK(rep.dtype == kDtypeB);
    CHECK(rep.length == 1);
    CHECK(rep.ndims == 1);
    CHECK(rep.dims[0] == 3);
    CHECK(body == "abc");
    REQUIRE(Parse(Bytes(req, ""), rep, body));
    CHECK(rep.dtype == kDtypeT);
    CHECK(rep.ndims == 0);
}

TEST_CASE("scalar replies carry their value") {
    Header req, rep;
    std::string body;
    REQUIRE(Parse(Request(kLseek, 0, 0, ""), req, body));
    REQUIRE(Parse(ScalarQ(req, 1234567890123LL), rep, body));
    CHECK(rep.dtype == kDtypeQ);
    int64_t q;
    std::memcpy(&q, body.data(), 8);
    CHECK(q == 1234567890123LL);
    REQUIRE(Parse(ScalarL(req, -1, 3), rep, body));
    CHECK(rep.status == 3);
    CHECK(rep.dtype == kDtypeL);
}

TEST_CASE("Arg reads an unaligned int64 and refuses to read past dims") {
    char args[20];
    const uint32_t len = 0;
    const int32_t fd = 3, whence = 2;
    const int64_t off = 0x0102030405060708LL;
    std::memcpy(args, &len, 4);
    std::memcpy(args + 4, &fd, 4);
    std::memcpy(args + 8, &off, 8);
    std::memcpy(args + 16, &whence, 4);
    Header h;
    std::string body;
    REQUIRE(Parse(Request(kLseek, args, 20, ""), h, body));
    CHECK(Arg<int64_t>(h, 8) == 0x0102030405060708LL);
    CHECK(Arg<int32_t>(h, 16) == 2);
    CHECK(Arg<int64_t>(h, 28) == 0);
}

TEST_CASE("Parse leaves its outputs alone on failure") {
    Header h;
    std::memset(&h, 0, sizeof h);
    h.status = 77;
    std::string body = "keep";
    CHECK_FALSE(Parse(std::string(10, '\0'), h, body));
    CHECK(body == "keep");
    CHECK(h.status == 77);
}
