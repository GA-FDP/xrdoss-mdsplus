#ifndef FDP_PELICANSOURCE_HH
#define FDP_PELICANSOURCE_HH

#include "MdsioServer.hh"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>

typedef void CURL;

namespace fdp {

// Tree files from a Pelican federation over HTTPS.
//
// The director is asked once which cache to use; after that every request goes
// straight to that cache with the bearer token, on one kept-alive curl easy
// handle. When a source is destroyed (its MDSplus connection closed, i.e. its
// last tree closed) the handle and the cache choice are parked for the next
// source of the same federation in this process, so a pipeline that opens one
// tree per shot does not pay a DNS lookup, TLS handshake and director round
// trip per tree. That parking slot is the only static state: one atomic
// pointer tagged with the owning pid, no locks and no threads, because the
// xrdcl-pelican fork hang came from exactly those. A forked child never uses
// what its parent parked.
class PelicanSource : public FileSource {
public:
    explicit PelicanSource(const std::string &federation);   // "host[:port]"
    ~PelicanSource();

    OpenResult Open(const std::string &path, int64_t &size, std::string &error) override;
    bool Read(const std::string &path, int64_t offset, size_t count,
              std::string &out, std::string &error) override;

    // Call in a forked child before any other use. The inherited curl handle
    // shares its sockets and TLS state with the parent, so it must not be used
    // or even cleaned up (cleanup could send a TLS close on the parent's
    // connection). It is dropped and leaked; the caches stay valid.
    void AbandonConnectionsAfterFork();

    static const int64_t kBlock = 1 << 20;
    static const size_t kCacheLimit = static_cast<size_t>(256) << 20;

private:
    struct Response {
        long status;
        std::string body;
        std::string location;
        int64_t total;
        int64_t start;
    };

    enum CacheResult { kCacheOk, kCacheMissing, kCacheError };

    bool Fetch(const std::string &url, bool auth, int64_t lo, int64_t hi, size_t limit,
               Response &r, std::string &error);
    CacheResult EnsureCache(const std::string &path, std::string &cache, std::string &error);
    bool GetRange(const std::string &path, int64_t lo, int64_t hi,
                  Response &r, std::string &error);
    void Remember(const std::string &path, int64_t block, const std::string &bytes);

    CURL *curl_;
    std::string federation_;
    std::string director_;
    std::map<std::string, std::string> caches_;   // namespace -> cache origin
    std::string token_;
    std::map<std::string, int64_t> sizes_;
    std::set<std::string> missing_;
    std::map<std::pair<std::string, int64_t>, std::string> blocks_;
    size_t cached_bytes_;
};

std::string PelicanScheme();   // FDP_PELICAN_SCHEME (tests only) or "https"
std::string ParseDirectorEndpoint(const std::string &json);
std::string OriginOf(const std::string &url);
// FDP_PELICAN_ORIGIN: read every object from this server, skipping the director.
std::string OriginOverride();
int64_t ContentRangeTotal(const std::string &value);
int64_t ContentRangeStart(const std::string &value);   // -1 if absent or invalid
// https always; http only for a loopback federation host (127.0.0.1, localhost, ::1).
std::string HostPortOf(const std::string &origin);   // "" without a scheme
bool SchemeAllowed(const std::string &scheme, const std::string &federation);

}  // namespace fdp

#endif
