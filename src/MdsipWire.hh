#ifndef FDP_MDSIPWIRE_HH
#define FDP_MDSIPWIRE_HH

// The mdsip message format, for a transport that answers file-I/O requests
// itself. Field layout mirrors MsgHdr (mdstcpip/mdsip.h); MDS_IO argument
// offsets mirror mdsio_t (mdstcpip/mdsIo.h).

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "mdsip-pelican assumes a little-endian host"
#endif

namespace fdp {
namespace wire {

struct Header {
    int32_t msglen;
    int32_t status;
    int16_t length;
    uint8_t nargs;
    uint8_t descriptor_idx;
    uint8_t message_id;
    uint8_t dtype;
    int8_t  client_type;
    uint8_t ndims;
    int32_t dims[8];
};
static_assert(sizeof(Header) == 48, "MsgHdr is 48 bytes");
static_assert(offsetof(Header, length) == 8, "MsgHdr.length at 8");
static_assert(offsetof(Header, nargs) == 10, "MsgHdr.nargs at 10");
static_assert(offsetof(Header, dims) == 16, "MsgHdr.dims at 16");

enum Op : uint8_t {
    kOpen = 1, kClose = 2, kLseek = 3, kRead = 4, kWrite = 5, kLock = 6,
    kExists = 7, kRemove = 8, kRename = 9, kReadX = 10, kParallel = 11,
    kOpenOne = 12
};

const uint8_t kDtypeB = 6, kDtypeL = 8, kDtypeQ = 9, kDtypeT = 14;
const uint8_t kBigEndianFlag = 0x80, kCompressedFlag = 0x20;
const int32_t kMdsipVersion = 3;
const int32_t kTreeSuccess = 265389633;
const int32_t kWriteFlags = 0x1 | 0x2 | 0x40 | 0x80 | 0x200;  // WRONLY RDWR CREAT EXCL TRUNC

inline bool Parse(const std::string &msg, Header &h, std::string &body) {
    if (msg.size() < sizeof(Header)) return false;
    Header tmp;
    std::memcpy(&tmp, msg.data(), sizeof(Header));
    if (tmp.msglen < static_cast<int32_t>(sizeof(Header)) ||
        static_cast<size_t>(tmp.msglen) > msg.size())
        return false;
    h = tmp;
    body.assign(msg, sizeof(Header), tmp.msglen - sizeof(Header));
    return true;
}

template <typename T>
T Arg(const Header &h, size_t offset) {
    static_assert(sizeof(T) <= sizeof(Header::dims), "argument wider than dims");
    T v = T();
    if (offset + sizeof(T) <= sizeof(h.dims))
        std::memcpy(&v, reinterpret_cast<const char *>(h.dims) + offset, sizeof(T));
    return v;
}

inline std::string Reply(const Header &req, int32_t status, uint8_t dtype,
                         int16_t length, const std::string &data,
                         uint8_t ndims, int32_t dims0) {
    Header r;
    std::memset(&r, 0, sizeof r);
    r.msglen = static_cast<int32_t>(sizeof(Header) + data.size());
    r.status = status;
    r.length = length;
    r.message_id = req.message_id;
    r.dtype = dtype;
    r.client_type = req.client_type;
    r.ndims = ndims;
    r.dims[0] = dims0;
    std::string out(reinterpret_cast<const char *>(&r), sizeof r);
    out += data;
    return out;
}

inline std::string ScalarL(const Header &req, int32_t v, int32_t status = 1) {
    return Reply(req, status, kDtypeL, 4,
                 std::string(reinterpret_cast<const char *>(&v), 4), 0, 0);
}

inline std::string ScalarQ(const Header &req, int64_t v) {
    return Reply(req, 1, kDtypeQ, 8,
                 std::string(reinterpret_cast<const char *>(&v), 8), 0, 0);
}

inline std::string Bytes(const Header &req, const std::string &data,
                         int32_t status = 1) {
    if (data.empty()) return Reply(req, status, kDtypeT, 0, std::string(), 0, 0);
    return Reply(req, status, kDtypeB, 1, data, 1,
                 static_cast<int32_t>(data.size()));
}

inline std::string Failure(const Header &req) {
    return Reply(req, 0, 0, 0, std::string(), 0, 0);
}

inline std::string LoginReply(const Header &login) {
    Header r = login;
    r.msglen = sizeof(Header);
    r.status = 1;  // success, compression level 0
    r.ndims = 1;
    std::memset(r.dims, 0, sizeof r.dims);
    r.dims[0] = kMdsipVersion;
    return std::string(reinterpret_cast<const char *>(&r), sizeof r);
}

// Builds a client-side message. Used by the tests.
inline std::string Request(uint8_t op, const void *args, size_t args_len,
                           const std::string &body, uint8_t nargs = 0,
                           uint8_t message_id = 1, uint8_t client_type = 0x0f) {
    Header h;
    std::memset(&h, 0, sizeof h);
    h.msglen = static_cast<int32_t>(sizeof(Header) + body.size());
    h.nargs = nargs;
    h.descriptor_idx = op;
    h.message_id = message_id;
    h.client_type = static_cast<int8_t>(client_type);
    const size_t n = args_len < sizeof h.dims ? args_len : sizeof h.dims;
    h.ndims = static_cast<uint8_t>(n / 4);
    if (n) std::memcpy(h.dims, args, n);
    std::string out(reinterpret_cast<const char *>(&h), sizeof h);
    out += body;
    return out;
}

}  // namespace wire
}  // namespace fdp

#endif
