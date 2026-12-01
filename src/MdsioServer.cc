#include "MdsioServer.hh"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace fdp {

namespace {
std::string CString(const std::string &s) { return s.substr(0, s.find('\0')); }
}  // namespace

MdsioServer::MdsioServer(FileSource &source)
    : source_(source), logged_in_(false), next_fd_(1) {}

int32_t MdsioServer::AddFile(const std::string &path, int64_t size) {
    const int32_t fd = next_fd_++;
    OpenFile f;
    f.path = path;
    f.size = size;
    f.pos = 0;
    files_[fd] = f;
    return fd;
}

bool MdsioServer::Handle(const std::string &msg, std::string &reply) {
    wire::Header h;
    std::string body;
    if (!wire::Parse(msg, h, body)) { error_ = "malformed mdsip message"; return false; }
    const uint8_t ct = static_cast<uint8_t>(h.client_type);
    if (ct & wire::kBigEndianFlag) { error_ = "big-endian clients are not supported"; return false; }
    if (!logged_in_) {
        logged_in_ = true;
        reply = wire::LoginReply(h);
        return true;
    }
    if (ct & wire::kCompressedFlag) { error_ = "compressed messages are not supported"; return false; }

    // descriptor_idx < nargs is an expression to evaluate: this transport
    // serves files, it does not run TDI.
    if (h.descriptor_idx < h.nargs) { reply = wire::Failure(h); return true; }

    switch (h.descriptor_idx) {
        case wire::kOpenOne:
            return OpenOne(h, body, reply);
        case wire::kOpen:
            return OpenPlain(h, body, reply);
        case wire::kClose:
            reply = wire::ScalarL(h, files_.erase(wire::Arg<int32_t>(h, 4)) ? 0 : -1);
            return true;
        case wire::kLseek: {
            const int32_t fd = wire::Arg<int32_t>(h, 4);
            const int64_t offset = wire::Arg<int64_t>(h, 8);
            const int32_t whence = wire::Arg<int32_t>(h, 16);
            std::map<int32_t, OpenFile>::iterator it = files_.find(fd);
            if (it == files_.end() || whence < 0 || whence > 2) {
                reply = wire::ScalarQ(h, -1);
                return true;
            }
            OpenFile &f = it->second;
            const int64_t base = whence == 0 ? 0 : whence == 1 ? f.pos : f.size;
            int64_t np;
            if (__builtin_add_overflow(base, offset, &np) || np < 0) {
                reply = wire::ScalarQ(h, -1);
                return true;
            }
            f.pos = np;
            reply = wire::ScalarQ(h, f.pos);
            return true;
        }
        case wire::kRead: {
            const int32_t fd = wire::Arg<int32_t>(h, 4);
            std::map<int32_t, OpenFile>::iterator it = files_.find(fd);
            if (it == files_.end()) { reply = wire::Bytes(h, std::string()); return true; }
            return ReadAt(h, fd, it->second.pos, wire::Arg<uint32_t>(h, 8), true, reply);
        }
        case wire::kReadX:
            return ReadAt(h, wire::Arg<int32_t>(h, 4), wire::Arg<int64_t>(h, 8),
                          wire::Arg<uint32_t>(h, 16), false, reply);
        case wire::kLock:
            reply = wire::ScalarL(h, 1);   // read-only objects: nothing to lock
            return true;
        case wire::kExists: {
            int64_t size = 0;
            std::string err;
            const FileSource::OpenResult r = source_.Open(CString(body), size, err);
            if (r == FileSource::kError) { error_ = err; return false; }
            const bool found = r == FileSource::kFound;
            reply = wire::ScalarL(h, found ? 1 : 0);
            return true;
        }
        default:   // WRITE, REMOVE, RENAME, PARALLEL, anything new
            reply = wire::Failure(h);
            return true;
    }
}

bool MdsioServer::OpenOne(const wire::Header &h, const std::string &body, std::string &reply) {
    const int32_t shot = wire::Arg<int32_t>(h, 4);
    const int32_t type = wire::Arg<int32_t>(h, 8);
    const int32_t is_new = wire::Arg<int32_t>(h, 12);
    const int32_t edit = wire::Arg<int32_t>(h, 16);
    const size_t nul = body.find('\0');
    const std::string tree = body.substr(0, nul);
    const std::string paths = nul == std::string::npos ? std::string() : CString(body.substr(nul + 1));
    const std::string name = TreeFileName(tree, shot, type);

    int32_t fd = -1;
    std::string full;
    if (!is_new && !edit && !name.empty()) {
        const std::vector<std::string> alts = SplitAlternatives(paths);
        const std::vector<size_t> order = order_.Order(tree, alts.size());
        for (size_t k = 0; k < order.size(); ++k) {
            const std::string candidate = JoinPath(alts[order[k]], name);
            int64_t size = 0;
            std::string err;
            const FileSource::OpenResult r = source_.Open(candidate, size, err);
            if (r == FileSource::kFound) {
                fd = AddFile(candidate, size);
                full = candidate;
                order_.Hit(tree, order[k]);
                break;
            }
            if (r == FileSource::kError) {
                // Fail the connection rather than try the next alternative: a
                // network error must not turn into "file not found".
                error_ = err;
                return false;
            }
        }
    }

    std::string msg(8, '\0');
    const int32_t status = wire::kTreeSuccess;
    std::memcpy(&msg[0], &status, 4);
    std::memcpy(&msg[4], &fd, 4);
    if (fd >= 0) {
        msg += full;
        msg += '\0';
    }
    reply = wire::Reply(h, 3, wire::kDtypeB, 1, msg, 1, static_cast<int32_t>(msg.size()));
    return true;
}

bool MdsioServer::OpenPlain(const wire::Header &h, const std::string &body, std::string &reply) {
    const int32_t options = wire::Arg<int32_t>(h, 4);
    int32_t fd = -1;
    if (!(options & wire::kWriteFlags)) {
        const std::string path = CString(body);
        int64_t size = 0;
        std::string err;
        const FileSource::OpenResult r = source_.Open(path, size, err);
        if (r == FileSource::kFound) fd = AddFile(path, size);
        else if (r == FileSource::kError) { error_ = err; return false; }
    }
    reply = wire::ScalarL(h, fd, 3);
    return true;
}

bool MdsioServer::ReadAt(const wire::Header &h, int32_t fd, int64_t offset,
                         uint32_t count, bool advance, std::string &reply) {
    std::map<int32_t, OpenFile>::iterator it = files_.find(fd);
    if (it == files_.end()) { reply = wire::Bytes(h, std::string()); return true; }
    OpenFile &f = it->second;
    std::string data;
    if (offset >= 0 && offset < f.size && count > 0) {
        const size_t n = static_cast<size_t>(std::min<int64_t>(count, f.size - offset));
        if (n > kMaxRead) {
            error_ = "read of " + std::to_string(n) + " bytes exceeds the 1 GiB cap";
            return false;
        }
        if (!source_.Read(f.path, offset, n, data, error_)) return false;
        if (data.size() != n) {
            error_ = "short read from source for " + f.path;
            return false;
        }
    }
    if (advance) f.pos = offset + static_cast<int64_t>(data.size());
    reply = wire::Bytes(h, data);
    return true;
}

}  // namespace fdp
