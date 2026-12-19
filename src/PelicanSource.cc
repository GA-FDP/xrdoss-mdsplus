#include "PelicanSource.hh"
#include "HttpTunnel.hh"   // FindBearerToken

#include <curl/curl.h>

#include <algorithm>
#include <atomic>
#include <new>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <unistd.h>

namespace fdp {

namespace {

const char *kUserAgent = "mdsip-pelican";

struct BodySink {
    std::string *out;
    size_t limit;
    bool overflow;
};

size_t WriteBody(char *p, size_t size, size_t n, void *ud) {
    BodySink *s = static_cast<BodySink *>(ud);
    if (s->out->size() + size * n > s->limit) { s->overflow = true; return 0; }
    s->out->append(p, size * n);
    return size * n;
}

const size_t kSmallLimit = 64 * 1024;   // well-known document, director reply

struct HeaderSink {
    std::string location;
    std::string content_range;
};

std::string Trim(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

size_t WriteHeader(char *p, size_t size, size_t n, void *ud) {
    const std::string line(p, size * n);
    const size_t colon = line.find(':');
    if (colon != std::string::npos) {
        std::string name = line.substr(0, colon);
        for (size_t i = 0; i < name.size(); ++i)
            name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
        HeaderSink *h = static_cast<HeaderSink *>(ud);
        if (name == "location") h->location = Trim(line.substr(colon + 1));
        else if (name == "content-range") h->content_range = Trim(line.substr(colon + 1));
    }
    return size * n;
}

}  // namespace

std::string PelicanScheme() {
    const char *s = std::getenv("FDP_PELICAN_SCHEME");
    return (s && *s) ? std::string(s) : std::string("https");
}

std::string ParseDirectorEndpoint(const std::string &json) {
    const std::string key = "\"director_endpoint\"";
    const size_t k = json.find(key);
    if (k == std::string::npos) return std::string();
    const size_t colon = json.find(':', k + key.size());
    if (colon == std::string::npos) return std::string();
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return std::string();
    const size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return std::string();
    std::string v = json.substr(q1 + 1, q2 - q1 - 1);
    while (!v.empty() && v[v.size() - 1] == '/') v.erase(v.size() - 1);
    return v;
}

std::string OriginOf(const std::string &url) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return std::string();
    const size_t e = url.find_first_of("/?#", s + 3);
    return e == std::string::npos ? url : url.substr(0, e);
}

std::string OriginOverride() {
    const char *s = std::getenv("FDP_PELICAN_ORIGIN");
    if (!s || !*s) return std::string();
    // A value without a scheme is returned as is, so the caller rejects it
    // instead of quietly reading through the caches.
    const std::string o = OriginOf(s);
    return o.empty() ? std::string(s) : o;
}

int64_t ContentRangeTotal(const std::string &v) {
    const size_t slash = v.rfind('/');
    if (slash == std::string::npos || slash + 1 >= v.size()) return -1;
    const char *start = v.c_str() + slash + 1;
    if (!std::isdigit(static_cast<unsigned char>(*start))) return -1;   // "*", sign, junk
    char *end = 0;
    errno = 0;
    const long long t = std::strtoll(start, &end, 10);
    if (errno == ERANGE || *end != '\0') return -1;
    return static_cast<int64_t>(t);
}

int64_t ContentRangeStart(const std::string &v) {
    size_t i = v.find_first_not_of(" \t", v.compare(0, 5, "bytes") == 0 ? 5 : 0);
    if (i == std::string::npos || !std::isdigit(static_cast<unsigned char>(v[i]))) return -1;
    const char *start = v.c_str() + i;
    char *end = 0;
    errno = 0;
    const long long t = std::strtoll(start, &end, 10);
    if (errno == ERANGE || *end != '-') return -1;
    return static_cast<int64_t>(t);
}

std::string HostPortOf(const std::string &origin) {
    const size_t s = origin.find("://");
    return s == std::string::npos ? std::string() : origin.substr(s + 3);
}

bool SchemeAllowed(const std::string &scheme, const std::string &federation) {
    if (federation.find_first_of("@/?#") != std::string::npos) return false;
    if (scheme == "https") return true;
    if (scheme != "http") return false;
    std::string host = federation;
    if (!host.empty() && host[0] == '[') {
        const size_t close = host.find(']');
        if (close == std::string::npos) return false;
        host = host.substr(1, close - 1);
    } else if (std::count(host.begin(), host.end(), ':') == 1) {
        host = host.substr(0, host.find(':'));
    }
    return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

namespace {

// A closed source's connection, waiting for the next source in this process.
struct Parked {
    pid_t pid;
    std::string federation;
    CURL *curl;
    std::string director;
    std::map<std::string, std::string> caches;
};

// "/fdp-d3d/archives/x" -> "/fdp-d3d"
std::string NamespaceOf(const std::string &path) {
    const size_t e = path.find('/', 1);
    return e == std::string::npos ? path : path.substr(0, e);
}

std::atomic<Parked *> g_parked(0);

// Frees a parked entry. Its handle is cleaned up only by the process that
// parked it: in a forked child the handle shares the parent's sockets and TLS
// state, so it is leaked untouched, as AbandonConnectionsAfterFork does.
void Discard(Parked *p) {
    if (!p) return;
    if (p->pid == getpid() && p->curl) curl_easy_cleanup(p->curl);
    delete p;
}

}  // namespace

PelicanSource::PelicanSource(const std::string &federation)
    : curl_(0), federation_(federation), token_(FindBearerToken()), cached_bytes_(0) {
    Parked *p = g_parked.exchange(0);
    if (p && p->pid == getpid() && p->federation == federation_) {
        curl_ = p->curl;
        director_ = p->director;
        caches_.swap(p->caches);
        p->curl = 0;
    }
    Discard(p);
}

PelicanSource::~PelicanSource() {
    if (!curl_) return;
    Parked *p = new (std::nothrow) Parked();
    if (!p) { curl_easy_cleanup(curl_); return; }
    p->pid = getpid();
    p->federation = federation_;
    p->curl = curl_;
    p->director = director_;
    p->caches.swap(caches_);
    Discard(g_parked.exchange(p));
}

void PelicanSource::AbandonConnectionsAfterFork() { curl_ = 0; }

// Servers must honour Range for files over 1 MiB; a 200 is an error there.
bool PelicanSource::Fetch(const std::string &url, bool auth, int64_t lo, int64_t hi,
                          size_t limit, Response &r, std::string &error) {
    if (!curl_) {
        curl_ = curl_easy_init();
        if (!curl_) { error = "curl_easy_init failed"; return false; }
    }
    curl_easy_reset(curl_);   // keeps the connection cache, clears options
    r.status = 0;
    r.body.clear();
    r.location.clear();
    r.total = -1;
    r.start = -1;
    BodySink sink = { &r.body, limit, false };
    HeaderSink hs;
    struct curl_slist *hdrs = 0;
    if (auth && !token_.empty())
        hdrs = curl_slist_append(hdrs, ("Authorization: Bearer " + token_).c_str());
    std::string range;
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, kUserAgent);
    {
        // The token must never travel over a protocol other than the one checked.
        const std::string scheme = PelicanScheme();
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(curl_, CURLOPT_PROTOCOLS_STR, scheme.c_str());
#else
        curl_easy_setopt(curl_, CURLOPT_PROTOCOLS,
                         scheme == "http" ? static_cast<long>(CURLPROTO_HTTP)
                                          : static_cast<long>(CURLPROTO_HTTPS));
#endif
    }
    // Same opt-in custom CA as HttpTunnel; verification stays on by default.
    const char *cainfo = std::getenv("FDP_TUNNEL_CAINFO");
    if (cainfo && *cainfo) curl_easy_setopt(curl_, CURLOPT_CAINFO, cainfo);
    if (hdrs) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hdrs);
    if (lo >= 0) {
        range = std::to_string(lo) + "-" + std::to_string(hi);
        curl_easy_setopt(curl_, CURLOPT_RANGE, range.c_str());
    }
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, WriteHeader);
    curl_easy_setopt(curl_, CURLOPT_HEADERDATA, &hs);
    const CURLcode rc = curl_easy_perform(curl_);
    if (hdrs) curl_slist_free_all(hdrs);
    if (rc != CURLE_OK) {
        if (sink.overflow) {
            error = "response from " + OriginOf(url) + " larger than requested";
            return false;
        }
        error = std::string("request to ") + OriginOf(url) + " failed: " + curl_easy_strerror(rc);
        return false;
    }
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
    r.location = hs.location;
    r.total = ContentRangeTotal(hs.content_range);
    r.start = ContentRangeStart(hs.content_range);
    return true;
}

PelicanSource::CacheResult PelicanSource::EnsureCache(const std::string &path,
                                                      std::string &cache, std::string &error) {
    const std::map<std::string, std::string>::const_iterator known = caches_.find(NamespaceOf(path));
    if (known != caches_.end()) {
        cache = known->second;
        return kCacheOk;
    }
    const std::string scheme = PelicanScheme();
    if (!SchemeAllowed(scheme, federation_)) {
        error = "refusing " + scheme + " for federation " + federation_ + ": https required";
        return kCacheError;
    }
    const std::string pinned = OriginOverride();
    if (!pinned.empty()) {
        if (pinned.compare(0, scheme.size() + 3, scheme + "://") != 0 ||
            !SchemeAllowed(scheme, HostPortOf(pinned))) {
            error = "FDP_PELICAN_ORIGIN " + pinned + " is not " + scheme;
            return kCacheError;
        }
        cache = pinned;
        return kCacheOk;
    }
    Response r;
    if (director_.empty()) {
        if (!Fetch(scheme + "://" + federation_ + "/.well-known/pelican-configuration",
                   false, -1, -1, kSmallLimit, r, error))
            return kCacheError;
        if (r.status != 200) {
            error = "federation " + federation_ + " answered " + std::to_string(r.status) +
                    " for its well-known document";
            return kCacheError;
        }
        const std::string d = ParseDirectorEndpoint(r.body);
        if (d.empty()) {
            error = "no director_endpoint in the well-known document of " + federation_;
            return kCacheError;
        }
        const std::string dorigin = OriginOf(d);
        if (dorigin.compare(0, scheme.size() + 3, scheme + "://") != 0) {
            error = "director origin " + dorigin + " is not " + scheme;
            return kCacheError;
        }
        if (!SchemeAllowed(scheme, HostPortOf(dorigin))) {
            error = "refusing " + scheme + " to non-loopback " + dorigin;
            return kCacheError;
        }
        director_ = d;
    }
    if (!Fetch(director_ + path, true, 0, 0, kSmallLimit, r, error)) return kCacheError;
    if (r.status == 404) return kCacheMissing;
    if (r.status < 300 || r.status >= 400 || r.location.empty()) {
        error = "director answered " + std::to_string(r.status) + " for " + path;
        return kCacheError;
    }
    const std::string corigin = OriginOf(r.location);
    if (corigin.empty()) { error = "director redirect for " + path + " has no origin"; return kCacheError; }
    if (corigin.compare(0, scheme.size() + 3, scheme + "://") != 0) {
        error = "cache origin " + corigin + " is not " + scheme;
        return kCacheError;
    }
    if (!SchemeAllowed(scheme, HostPortOf(corigin))) {
        error = "refusing " + scheme + " to non-loopback " + corigin;
        return kCacheError;
    }
    // The cache is reduced to its origin and reused for every object of the
    // namespace; correct for OSDF, where caches serve the namespace at their root.
    // Another namespace may be routed to another cache, so it asks again.
    caches_[NamespaceOf(path)] = corigin;
    cache = corigin;
    return kCacheOk;
}

bool PelicanSource::GetRange(const std::string &path, int64_t lo, int64_t hi,
                             Response &r, std::string &error) {
    bool reread_token = false, asked_director_again = false;
    for (;;) {
        std::string cache;
        const CacheResult cr = EnsureCache(path, cache, error);
        if (cr == kCacheError) return false;
        if (cr == kCacheMissing) {   // the director does not know the object
            r.status = 404;
            r.body.clear();
            return true;
        }
        if (Fetch(cache + path, true, lo, hi, std::max<size_t>(static_cast<size_t>(hi - lo + 1), kSmallLimit), r, error)) {
            if (r.status == 401 || r.status == 403) {
                if (reread_token) {
                    error = "cache refused the bearer token for " + path +
                            " (check BEARER_TOKEN or ~/.fdp/token)";
                    return false;
                }
                token_ = FindBearerToken();   // 24 h OAuth tokens: pick up a refreshed one
                reread_token = true;
                continue;
            }
            if (r.status == 404 || r.status == 416) return true;
            if (r.status == 206) {
                const int64_t last = r.total < 0 ? -1 : std::min<int64_t>(hi, r.total - 1);
                if (r.start == lo && last >= lo &&
                    static_cast<int64_t>(r.body.size()) == last - lo + 1)
                    return true;
                error = "inconsistent range reply for " + path;
            } else if (r.status == 200) {
                if (lo == 0 && static_cast<int64_t>(r.body.size()) <= hi - lo + 1) return true;
                error = "inconsistent range reply for " + path;
            } else {
                error = "cache answered " + std::to_string(r.status) + " for " + path;
            }
        }
        if (asked_director_again) return false;
        caches_.erase(NamespaceOf(path));   // the cache may be gone; let the director pick again
        asked_director_again = true;
    }
}

void PelicanSource::Remember(const std::string &path, int64_t block, const std::string &bytes) {
    if (cached_bytes_ + bytes.size() > kCacheLimit) {
        blocks_.clear();
        cached_bytes_ = 0;
    }
    cached_bytes_ += bytes.size();
    blocks_[std::make_pair(path, block)] = bytes;
}

FileSource::OpenResult PelicanSource::Open(const std::string &path, int64_t &size,
                                           std::string &error) {
    if (missing_.count(path)) return kMissing;
    const std::map<std::string, int64_t>::const_iterator known = sizes_.find(path);
    if (known != sizes_.end()) { size = known->second; return kFound; }

    // The first block doubles as the existence probe and gives the size.
    Response r;
    if (!GetRange(path, 0, kBlock - 1, r, error)) return kError;
    if (r.status == 404) { missing_.insert(path); return kMissing; }
    if (r.status == 416) size = 0;
    else if (r.status == 200) size = static_cast<int64_t>(r.body.size());
    else {
        size = r.total;
        if (size < 0) { error = "no Content-Range total for " + path; return kError; }
    }
    sizes_[path] = size;
    for (int64_t off = 0; off < static_cast<int64_t>(r.body.size()); off += kBlock)
        Remember(path, off / kBlock, r.body.substr(static_cast<size_t>(off), kBlock));
    return kFound;
}

bool PelicanSource::Read(const std::string &path, int64_t offset, size_t count,
                         std::string &out, std::string &error) {
    out.clear();
    const std::map<std::string, int64_t>::const_iterator known = sizes_.find(path);
    if (known == sizes_.end()) { error = "read of unopened " + path; return false; }
    const int64_t size = known->second;
    if (offset + static_cast<int64_t>(count) > size) { error = "read past end of " + path; return false; }
    const int64_t end = std::min<int64_t>(offset + static_cast<int64_t>(count), size);
    while (offset < end) {
        const int64_t b = offset / kBlock;
        std::map<std::pair<std::string, int64_t>, std::string>::const_iterator it =
            blocks_.find(std::make_pair(path, b));
        if (it == blocks_.end()) {
            const int64_t lo = b * kBlock;
            const int64_t hi = std::min<int64_t>(lo + kBlock, size) - 1;
            Response r;
            if (!GetRange(path, lo, hi, r, error)) return false;
            if (r.status == 206) Remember(path, b, r.body);
            else {
                error = "cache answered " + std::to_string(r.status) + " reading " + path;
                return false;
            }
            it = blocks_.find(std::make_pair(path, b));
        }
        const std::string &blk = it->second;
        const int64_t k = offset - b * kBlock;
        if (k >= static_cast<int64_t>(blk.size())) { error = "short block for " + path; return false; }
        const int64_t take = std::min<int64_t>(end - offset, static_cast<int64_t>(blk.size()) - k);
        out.append(blk, static_cast<size_t>(k), static_cast<size_t>(take));
        offset += take;
    }
    return true;
}

}  // namespace fdp
