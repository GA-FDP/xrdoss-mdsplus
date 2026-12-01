#include "PelicanSource.hh"
#include "HttpTunnel.hh"   // FindBearerToken

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace fdp {

namespace {

const char *kUserAgent = "mdsip-pelican";

size_t WriteBody(char *p, size_t size, size_t n, void *ud) {
    static_cast<std::string *>(ud)->append(p, size * n);
    return size * n;
}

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

int64_t ContentRangeTotal(const std::string &v) {
    const size_t slash = v.rfind('/');
    if (slash == std::string::npos || slash + 1 >= v.size() || v[slash + 1] == '*') return -1;
    const char *start = v.c_str() + slash + 1;
    char *end = 0;
    const long long t = std::strtoll(start, &end, 10);
    return end == start ? -1 : static_cast<int64_t>(t);
}

PelicanSource::PelicanSource(const std::string &federation)
    : curl_(0), federation_(federation), token_(FindBearerToken()), cached_bytes_(0) {}

PelicanSource::~PelicanSource() {
    if (curl_) curl_easy_cleanup(curl_);
}

void PelicanSource::AbandonConnectionsAfterFork() { curl_ = 0; }

bool PelicanSource::Fetch(const std::string &url, bool auth, int64_t lo, int64_t hi,
                          Response &r, std::string &error) {
    if (!curl_) {
        curl_ = curl_easy_init();
        if (!curl_) { error = "curl_easy_init failed"; return false; }
    }
    curl_easy_reset(curl_);   // keeps the connection cache, clears options
    r.status = 0;
    r.body.clear();
    r.location.clear();
    r.total = -1;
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
    // Same opt-in custom CA as HttpTunnel; verification stays on by default.
    const char *cainfo = std::getenv("FDP_TUNNEL_CAINFO");
    if (cainfo && *cainfo) curl_easy_setopt(curl_, CURLOPT_CAINFO, cainfo);
    if (hdrs) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hdrs);
    if (lo >= 0) {
        range = std::to_string(lo) + "-" + std::to_string(hi);
        curl_easy_setopt(curl_, CURLOPT_RANGE, range.c_str());
    }
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, WriteHeader);
    curl_easy_setopt(curl_, CURLOPT_HEADERDATA, &hs);
    const CURLcode rc = curl_easy_perform(curl_);
    if (hdrs) curl_slist_free_all(hdrs);
    if (rc != CURLE_OK) {
        error = std::string("request to ") + OriginOf(url) + " failed: " + curl_easy_strerror(rc);
        return false;
    }
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
    r.location = hs.location;
    r.total = ContentRangeTotal(hs.content_range);
    return true;
}

bool PelicanSource::EnsureCache(const std::string &path, std::string &error) {
    if (!cache_.empty()) return true;
    Response r;
    if (director_.empty()) {
        if (!Fetch(PelicanScheme() + "://" + federation_ + "/.well-known/pelican-configuration",
                   false, -1, -1, r, error))
            return false;
        if (r.status != 200) {
            error = "federation " + federation_ + " answered " + std::to_string(r.status) +
                    " for its well-known document";
            return false;
        }
        director_ = ParseDirectorEndpoint(r.body);
        if (director_.empty()) {
            error = "no director_endpoint in the well-known document of " + federation_;
            return false;
        }
    }
    if (!Fetch(director_ + path, true, 0, 0, r, error)) return false;
    if (r.status < 300 || r.status >= 400 || r.location.empty()) {
        error = "director answered " + std::to_string(r.status) + " for " + path;
        return false;
    }
    cache_ = OriginOf(r.location);
    if (cache_.empty()) { error = "director redirect for " + path + " has no origin"; return false; }
    return true;
}

bool PelicanSource::GetRange(const std::string &path, int64_t lo, int64_t hi,
                             Response &r, std::string &error) {
    bool reread_token = false, asked_director_again = false;
    for (;;) {
        if (!EnsureCache(path, error)) return false;
        if (Fetch(cache_ + path, true, lo, hi, r, error)) {
            if ((r.status == 401 || r.status == 403) && !reread_token) {
                token_ = FindBearerToken();   // 24 h OAuth tokens: pick up a refreshed one
                reread_token = true;
                continue;
            }
            if (r.status == 200 || r.status == 206 || r.status == 404 || r.status == 416)
                return true;
            error = "cache answered " + std::to_string(r.status) + " for " + path;
        }
        if (asked_director_again) return false;
        cache_.clear();   // the cache may be gone; let the director pick again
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
            else if (r.status == 200 && static_cast<int64_t>(r.body.size()) > lo)
                Remember(path, b, r.body.substr(static_cast<size_t>(lo),
                                                static_cast<size_t>(hi - lo + 1)));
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
