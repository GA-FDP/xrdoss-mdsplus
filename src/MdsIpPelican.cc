// libMdsIpPELICAN.so -- an MDSplus transport that serves thick-client file
// I/O from a Pelican federation.
//
// A tree path like
//     pelican://osg-htc.org:443::/fdp-d3d/archives/mdsplus/codes/~t|/fdp-d3d/.../shots/~t
// makes treeshr split at "::" and call ConnectToMds("pelican://osg-htc.org:443").
// LoadIo() then loads this library and hands connect() "osg-htc.org:443".
// Every later message on the connection is an MDS_IO_* file request, which
// MdsioServer answers from PelicanSource: no server, no daemon, no TDI here.
#include "MdsioServer.hh"
#include "MdsipCall.hh"
#include "PelicanSource.hh"
#include "mdsip_io.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <unistd.h>

namespace {

struct PelicanSession {
    fdp::PelicanSource source;   // declared before server: server holds a reference
    fdp::MdsioServer   server;
    fdp::CallAssembler outgoing;
    std::string        answer;
    size_t             answer_off;
    pid_t              pid;

    explicit PelicanSession(const std::string &federation)
        : source(federation), server(source), answer_off(0), pid(getpid()) {}
};

PelicanSession *SessionOf(Connection *c) {
    if (!c) return 0;
    char *name = 0;
    FdpSocket fd = -1;
    size_t len = 0;
    void *info = ConnectionGetInfo(c, &name, &fd, &len);
    if (!info || len != sizeof(PelicanSession *)) return 0;
    return *static_cast<PelicanSession **>(info);
}

// The session for this connection, after making it safe to use in this
// process. A forked child inherits the parent's curl handles; they must be
// abandoned before anything (including ~PelicanSource) touches them.
PelicanSession *LiveSession(Connection *c) {
    PelicanSession *s = SessionOf(c);
    if (s && s->pid != getpid()) {
        s->source.AbandonConnectionsAfterFork();
        s->pid = getpid();
    }
    return s;
}

int pelican_connect(Connection *c, char * /*protocol*/, char *connectString) {
  try {
    std::string federation = connectString ? connectString : "";
    while (!federation.empty() && federation[federation.size() - 1] == '/')
        federation.erase(federation.size() - 1);
    if (federation.empty()) {
        std::fprintf(stderr, "mdsip-pelican: no federation host in the tree path\n");
        return -1;
    }
    PelicanSession *s = new (std::nothrow) PelicanSession(federation);
    if (!s) {
        std::fprintf(stderr, "mdsip-pelican: out of memory\n");
        return -1;
    }
    ConnectionSetInfo(c, const_cast<char *>("pelican"), -1, &s, sizeof(s));
    return 0;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "mdsip-pelican: %s\n", e.what());
    return -1;
  } catch (...) {
    std::fprintf(stderr, "mdsip-pelican: unknown error\n");
    return -1;
  }
}

ssize_t pelican_send(Connection *c, const void *buffer, size_t buflen, int /*nowait*/) {
    PelicanSession *s = 0;
    try {
        s = LiveSession(c);
        if (!s) return -1;

        const fdp::CallAssembler::Status st =
            s->outgoing.Append(static_cast<const char *>(buffer), buflen);
        if (st == fdp::CallAssembler::kMalformed) {
            std::fprintf(stderr, "mdsip-pelican: malformed outgoing mdsip stream\n");
            s->answer.clear();
            s->answer_off = 0;
            return -1;
        }
        if (st != fdp::CallAssembler::kComplete) return static_cast<ssize_t>(buflen);

        std::string reply;
        if (!s->server.Handle(s->outgoing.Take(), reply)) {
            std::fprintf(stderr, "mdsip-pelican: %s\n", s->server.LastError().c_str());
            s->answer.clear();
            s->answer_off = 0;
            return -1;
        }
        s->answer.swap(reply);
        s->answer_off = 0;
        return static_cast<ssize_t>(buflen);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "mdsip-pelican: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "mdsip-pelican: unknown error\n");
    }
    if (s) {
        s->answer.clear();
        s->answer_off = 0;
    }
    return -1;
}

ssize_t pelican_recv(Connection *c, void *buffer, size_t buflen) {
    PelicanSession *s = LiveSession(c);
    if (!s) return -1;
    const size_t left = s->answer.size() - s->answer_off;
    if (left == 0) {
        std::fprintf(stderr, "mdsip-pelican: no buffered answer to read\n");
        return -1;
    }
    const size_t n = buflen < left ? buflen : left;
    std::memcpy(buffer, s->answer.data() + s->answer_off, n);
    s->answer_off += n;
    if (s->answer_off == s->answer.size()) {
        s->answer.clear();
        s->answer_off = 0;
    }
    return static_cast<ssize_t>(n);
}

ssize_t pelican_recv_to(Connection *c, void *buffer, size_t len, int /*to_msec*/) {
    return pelican_recv(c, buffer, len);
}

int pelican_disconnect(Connection *c) {
    try {
        PelicanSession *s = LiveSession(c);
        if (!s) return 0;
        delete s;
        PelicanSession *null_ptr = 0;
        ConnectionSetInfo(c, const_cast<char *>("pelican"), -1, &null_ptr, sizeof(null_ptr));
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "mdsip-pelican: %s\n", e.what());
        return 0;
    } catch (...) {
        std::fprintf(stderr, "mdsip-pelican: unknown error\n");
        return 0;
    }
}

IoRoutines pelican_routines = {
    pelican_connect,    // connect
    pelican_send,       // send
    pelican_recv,       // recv
    0,                  // flush
    0,                  // listen
    0,                  // authorize
    0,                  // reuseCheck
    pelican_disconnect, // disconnect
    pelican_recv_to,    // recv_to
    0                   // check
};

}  // namespace

extern "C" __attribute__((visibility("default"))) IoRoutines *Io() {
    return &pelican_routines;
}
