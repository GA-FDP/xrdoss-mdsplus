#ifndef FDP_MDSIOSERVER_HH
#define FDP_MDSIOSERVER_HH

#include "MdsipWire.hh"
#include "PelicanPath.hh"

#include <cstdint>
#include <map>
#include <string>

namespace fdp {

// Where tree files come from. PelicanSource in production, a map in tests.
class FileSource {
public:
    enum OpenResult { kFound, kMissing, kError };
    virtual ~FileSource() {}
    virtual OpenResult Open(const std::string &path, int64_t &size, std::string &error) = 0;
    // Must return exactly `count` bytes; the caller never asks past the end.
    virtual bool Read(const std::string &path, int64_t offset, size_t count,
                      std::string &out, std::string &error) = 0;
};

// The server half of MDSplus thick-client file I/O (MDS_IO_*), read-only.
// One instance per connection: descriptors are per connection, as in mdsip.
class MdsioServer {
public:
    explicit MdsioServer(FileSource &source);

    // Replies carry int32 lengths; 256 MiB matches the block-cache cap and is far above any MDSplus record.
    static const uint32_t kMaxRead = 1u << 28;

    // One complete mdsip message in, one reply out. False means the
    // connection must fail; LastError() says why.
    bool Handle(const std::string &msg, std::string &reply);

    const std::string &LastError() const { return error_; }

private:
    struct OpenFile {
        std::string path;
        int64_t size;
        int64_t pos;
    };

    bool OpenOne(const wire::Header &h, const std::string &body, std::string &reply);
    bool OpenPlain(const wire::Header &h, const std::string &body, std::string &reply);
    bool ReadAt(const wire::Header &h, int32_t fd, int64_t offset, uint32_t count,
                bool advance, std::string &reply);
    int32_t AddFile(const std::string &path, int64_t size);

    FileSource &source_;
    bool logged_in_;
    int32_t next_fd_;
    std::map<int32_t, OpenFile> files_;
    AlternativeOrder order_;
    std::string error_;
};

}  // namespace fdp

#endif
