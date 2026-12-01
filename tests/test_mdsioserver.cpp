#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "MdsioServer.hh"
#include "MdsipWire.hh"

#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace fdp;
using namespace fdp::wire;

namespace {

// Packs MDS_IO arguments the way mdsio_t lays them out.
struct Args {
    std::string b;
    Args &u32(uint32_t v) { b.append(reinterpret_cast<char *>(&v), 4); return *this; }
    Args &i32(int32_t v) { b.append(reinterpret_cast<char *>(&v), 4); return *this; }
    Args &i64(int64_t v) { b.append(reinterpret_cast<char *>(&v), 8); return *this; }
};

struct FakeSource : FileSource {
    std::map<std::string, std::string> files;
    std::vector<std::string> opened;   // every Open, in order
    std::string fail_reads_of;         // Read of this path fails
    std::map<std::string, std::string> error_on;  // Open of path -> kError message
    std::map<std::string, int64_t> sizes;         // reported size override
    bool truncate_reads = false;                  // return one byte too few

    OpenResult Open(const std::string &path, int64_t &size, std::string &error) override {
        opened.push_back(path);
        std::map<std::string, std::string>::const_iterator e = error_on.find(path);
        if (e != error_on.end()) { error = e->second; return kError; }
        if (sizes.count(path)) { size = sizes[path]; return kFound; }
        std::map<std::string, std::string>::const_iterator it = files.find(path);
        if (it == files.end()) return kMissing;
        size = static_cast<int64_t>(it->second.size());
        return kFound;
    }
    bool Read(const std::string &path, int64_t offset, size_t count,
              std::string &out, std::string &error) override {
        if (path == fail_reads_of) { error = "simulated cache failure"; return false; }
        out = files[path].substr(static_cast<size_t>(offset), count);
        if (truncate_reads && !out.empty()) out.resize(out.size() - 1);
        return true;
    }
};

struct Answer {
    Header h;
    std::string body;
};

Answer Call(MdsioServer &s, const std::string &msg) {
    std::string raw;
    REQUIRE(s.Handle(msg, raw));
    Answer r;
    REQUIRE(Parse(raw, r.h, r.body));
    return r;
}

void Login(MdsioServer &s) { Call(s, Request(0, 0, 0, "tester")); }

std::string OpenOneMsg(const std::string &tree, const std::string &paths, int shot,
                       int type, int is_new = 0, int edit = 0) {
    const std::string body = tree + std::string(1, '\0') + paths + std::string(1, '\0');
    Args a;
    a.u32(static_cast<uint32_t>(body.size())).i32(shot).i32(type).i32(is_new).i32(edit);
    return Request(kOpenOne, a.b.data(), a.b.size(), body);
}

int32_t OpenOneFd(const Answer &r, std::string *path = 0) {
    REQUIRE(r.body.size() >= 8);
    int32_t status, fd;
    std::memcpy(&status, r.body.data(), 4);
    std::memcpy(&fd, r.body.data() + 4, 4);
    CHECK(status == kTreeSuccess);
    if (path && fd >= 0) *path = std::string(r.body.data() + 8);
    return fd;
}

}  // namespace

TEST_CASE("the first message is answered as a login") {
    FakeSource src;
    MdsioServer s(src);
    const Answer r = Call(s, Request(0, 0, 0, "tester", 0, 3));
    CHECK(r.h.status == 1);
    CHECK(r.h.dims[0] == kMdsipVersion);
    CHECK(r.h.message_id == 3);
}

TEST_CASE("OPEN_ONE finds the file in a later alternative and names it") {
    FakeSource src;
    src.files["/ns/shots/efit01/efit01_190000.tree"] = "TREEDATA";
    MdsioServer s(src);
    Login(s);
    const Answer r = Call(s, OpenOneMsg("efit01", "/ns/codes/efit01|/ns/shots/efit01", 190000, 1));
    CHECK(r.h.status == 3);
    CHECK(r.h.dtype == kDtypeB);
    std::string path;
    CHECK(OpenOneFd(r, &path) >= 0);
    CHECK(path == "/ns/shots/efit01/efit01_190000.tree");
    REQUIRE(src.opened.size() == 2);
    CHECK(src.opened[0] == "/ns/codes/efit01/efit01_190000.tree");
}

TEST_CASE("OPEN_ONE answers fd -1 when no alternative has the file") {
    FakeSource src;
    MdsioServer s(src);
    Login(s);
    CHECK(OpenOneFd(Call(s, OpenOneMsg("efit01", "/a|/b", 1, 1))) == -1);
}

TEST_CASE("the next tree tries the last winning alternative first") {
    FakeSource src;
    src.files["/ns/shots/d3d/d3d_042.tree"] = "x";
    src.files["/ns/shots/bolom/bolom_042.tree"] = "y";
    MdsioServer s(src);
    Login(s);
    Call(s, OpenOneMsg("d3d", "/ns/codes/d3d|/ns/shots/d3d", 42, 1));
    src.opened.clear();
    Call(s, OpenOneMsg("bolom", "/ns/codes/bolom|/ns/shots/bolom", 42, 1));
    REQUIRE(src.opened.size() == 1);
    CHECK(src.opened[0] == "/ns/shots/bolom/bolom_042.tree");
}

TEST_CASE("OPEN_ONE for edit or create is refused without touching the source") {
    FakeSource src;
    src.files["/a/t_001.tree"] = "x";
    MdsioServer s(src);
    Login(s);
    CHECK(OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 1, 0, 1))) == -1);
    CHECK(OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 1, 1, 0))) == -1);
    CHECK(src.opened.empty());
}

TEST_CASE("READ_X reads at an offset; READ and LSEEK track a position") {
    FakeSource src;
    src.files["/a/t_001.datafile"] = "0123456789";
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    REQUIRE(fd >= 0);

    Args rx;
    rx.u32(0).i32(fd).i64(3).u32(4);
    Answer r = Call(s, Request(kReadX, rx.b.data(), rx.b.size(), ""));
    CHECK(r.body == "3456");

    Args sk;
    sk.u32(0).i32(fd).i64(0).i32(2);  // SEEK_END
    r = Call(s, Request(kLseek, sk.b.data(), sk.b.size(), ""));
    int64_t pos;
    std::memcpy(&pos, r.body.data(), 8);
    CHECK(pos == 10);

    Args sk0;
    sk0.u32(0).i32(fd).i64(8).i32(0);  // SEEK_SET
    Call(s, Request(kLseek, sk0.b.data(), sk0.b.size(), ""));
    Args rd;
    rd.u32(0).i32(fd).u32(5);
    r = Call(s, Request(kRead, rd.b.data(), rd.b.size(), ""));
    CHECK(r.body == "89");
    r = Call(s, Request(kRead, rd.b.data(), rd.b.size(), ""));
    CHECK(r.h.dtype == kDtypeT);   // at EOF: an empty answer, not an error
}

TEST_CASE("CLOSE forgets the descriptor") {
    FakeSource src;
    src.files["/a/t_001.tree"] = "abc";
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 1)));
    Args c;
    c.u32(0).i32(fd);
    Answer cr = Call(s, Request(kClose, c.b.data(), c.b.size(), ""));
    int32_t cv;
    std::memcpy(&cv, cr.body.data(), 4);
    CHECK(cv == 0);
    cr = Call(s, Request(kClose, c.b.data(), c.b.size(), ""));   // already closed
    std::memcpy(&cv, cr.body.data(), 4);
    CHECK(cv == -1);
    Args rx;
    rx.u32(0).i32(fd).i64(0).u32(3);
    CHECK(Call(s, Request(kReadX, rx.b.data(), rx.b.size(), "")).h.dtype == kDtypeT);
}

TEST_CASE("plain OPEN works read-only and refuses write flags") {
    FakeSource src;
    src.files["/a/t_001.tree"] = "abc";
    MdsioServer s(src);
    Login(s);
    Args ro;
    ro.u32(0).i32(0x4000).i32(0);
    Answer r = Call(s, Request(kOpen, ro.b.data(), ro.b.size(), std::string("/a/t_001.tree") + '\0'));
    int32_t fd;
    std::memcpy(&fd, r.body.data(), 4);
    CHECK(fd >= 0);
    CHECK(r.h.status == 3);
    Args rw;
    rw.u32(0).i32(0x2).i32(0);
    r = Call(s, Request(kOpen, rw.b.data(), rw.b.size(), std::string("/a/t_001.tree") + '\0'));
    std::memcpy(&fd, r.body.data(), 4);
    CHECK(fd == -1);
}

TEST_CASE("LOCK succeeds and EXISTS reports presence") {
    FakeSource src;
    src.files["/a/f"] = "x";
    MdsioServer s(src);
    Login(s);
    int32_t v;
    Answer r = Call(s, Request(kLock, 0, 0, ""));
    std::memcpy(&v, r.body.data(), 4);
    CHECK(v == 1);
    r = Call(s, Request(kExists, 0, 0, std::string("/a/f") + '\0'));
    std::memcpy(&v, r.body.data(), 4);
    CHECK(v == 1);
    r = Call(s, Request(kExists, 0, 0, std::string("/a/g") + '\0'));
    std::memcpy(&v, r.body.data(), 4);
    CHECK(v == 0);
}

TEST_CASE("writes and expression evaluation are refused") {
    FakeSource src;
    MdsioServer s(src);
    Login(s);
    CHECK(Call(s, Request(kWrite, 0, 0, "data")).h.status == 0);
    CHECK(Call(s, Request(kRemove, 0, 0, "x")).h.status == 0);
    CHECK(Call(s, Request(0, 0, 0, "1+1", 2)).h.status == 0);  // descriptor_idx < nargs
}

TEST_CASE("a big-endian or compressing client fails the connection") {
    FakeSource src;
    MdsioServer s(src);
    std::string raw;
    CHECK_FALSE(s.Handle(Request(0, 0, 0, "x", 0, 1, 0x8f), raw));
    MdsioServer s2(src);
    Login(s2);
    CHECK_FALSE(s2.Handle(Request(kLock, 0, 0, "", 0, 1, 0x2f), raw));
}

TEST_CASE("a failed read fails the connection with a reason") {
    FakeSource src;
    src.files["/a/t_001.datafile"] = "0123";
    src.fail_reads_of = "/a/t_001.datafile";
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    Args rx;
    rx.u32(0).i32(fd).i64(0).u32(4);
    std::string raw;
    CHECK_FALSE(s.Handle(Request(kReadX, rx.b.data(), rx.b.size(), ""), raw));
    CHECK(s.LastError() == "simulated cache failure");
}

TEST_CASE("a source error in OPEN_ONE fails the connection and stops the search") {
    FakeSource src;
    src.error_on["/a/t_001.tree"] = "simulated outage";
    src.files["/b/t_001.tree"] = "x";
    MdsioServer s(src);
    Login(s);
    std::string raw;
    CHECK_FALSE(s.Handle(OpenOneMsg("t", "/a|/b", 1, 1), raw));
    CHECK(s.LastError() == "simulated outage");
    CHECK(src.opened.size() == 1);
}

TEST_CASE("a source error in plain OPEN or EXISTS fails the connection") {
    FakeSource src;
    src.error_on["/a/f"] = "simulated outage";
    MdsioServer s(src);
    Login(s);
    std::string raw;
    Args ro;
    ro.u32(0).i32(0x4000).i32(0);
    CHECK_FALSE(s.Handle(Request(kOpen, ro.b.data(), ro.b.size(), std::string("/a/f") + '\0'), raw));
    CHECK(s.LastError() == "simulated outage");
    MdsioServer s2(src);
    Login(s2);
    CHECK_FALSE(s2.Handle(Request(kExists, 0, 0, std::string("/a/f") + '\0'), raw));
    CHECK(s2.LastError() == "simulated outage");
}

TEST_CASE("a read larger than the cap fails the connection") {
    FakeSource src;
    src.sizes["/a/t_001.datafile"] = int64_t(1) << 31;
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    Args rx;
    rx.u32(0).i32(fd).i64(0).u32(0x7fffffff);
    std::string raw;
    CHECK_FALSE(s.Handle(Request(kReadX, rx.b.data(), rx.b.size(), ""), raw));
    CHECK_FALSE(s.LastError().empty());
}

TEST_CASE("LSEEK follows POSIX for SEEK_CUR, negative results and unknown fds") {
    FakeSource src;
    src.files["/a/t_001.datafile"] = "0123456789";
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    int64_t pos;
    Args a;
    a.u32(0).i32(fd).i64(4).i32(0);
    Call(s, Request(kLseek, a.b.data(), a.b.size(), ""));
    Args b;
    b.u32(0).i32(fd).i64(2).i32(1);   // SEEK_CUR
    Answer r = Call(s, Request(kLseek, b.b.data(), b.b.size(), ""));
    std::memcpy(&pos, r.body.data(), 8);
    CHECK(pos == 6);
    Args n;
    n.u32(0).i32(fd).i64(-100).i32(1);
    r = Call(s, Request(kLseek, n.b.data(), n.b.size(), ""));
    std::memcpy(&pos, r.body.data(), 8);
    CHECK(pos == -1);
    Args rd;
    rd.u32(0).i32(fd).u32(2);
    CHECK(Call(s, Request(kRead, rd.b.data(), rd.b.size(), "")).body == "67");
    Args u;
    u.u32(0).i32(999).i64(0).i32(0);
    r = Call(s, Request(kLseek, u.b.data(), u.b.size(), ""));
    std::memcpy(&pos, r.body.data(), 8);
    CHECK(pos == -1);
}

TEST_CASE("a short read from the source fails the connection") {
    FakeSource src;
    src.files["/a/t_001.datafile"] = "0123";
    src.truncate_reads = true;
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    Args rx;
    rx.u32(0).i32(fd).i64(0).u32(4);
    std::string raw;
    CHECK_FALSE(s.Handle(Request(kReadX, rx.b.data(), rx.b.size(), ""), raw));
    CHECK(s.LastError() == "short read from source for /a/t_001.datafile");
}

TEST_CASE("READ_X past EOF is an empty answer") {
    FakeSource src;
    src.files["/a/t_001.datafile"] = "0123";
    MdsioServer s(src);
    Login(s);
    const int32_t fd = OpenOneFd(Call(s, OpenOneMsg("t", "/a", 1, 3)));
    Args rx;
    rx.u32(0).i32(fd).i64(100).u32(4);
    CHECK(Call(s, Request(kReadX, rx.b.data(), rx.b.size(), "")).h.dtype == kDtypeT);
}
