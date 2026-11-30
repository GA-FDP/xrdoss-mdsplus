#include "PelicanPath.hh"

#include <cctype>
#include <cstdio>

namespace fdp {

std::string TreeFileName(const std::string &tree_in, int shot, int type) {
    const char *ext = 0;
    switch (type) {
        case kTreeFile: ext = ".tree"; break;
        case kNciFile:  ext = ".characteristics"; break;
        case kDataFile: ext = ".datafile"; break;
        default: return std::string();
    }
    std::string tree;
    for (char ch : tree_in) tree += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    char num[32];
    if (shot > 999) std::snprintf(num, sizeof num, "%d", shot);
    else if (shot > 0) std::snprintf(num, sizeof num, "%03d", shot);
    else std::snprintf(num, sizeof num, "model");
    return tree + "_" + num + ext;
}

std::vector<std::string> SplitAlternatives(const std::string &paths) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= paths.size()) {
        size_t bar = paths.find('|', start);
        if (bar == std::string::npos) bar = paths.size();
        std::string part = paths.substr(start, bar - start);
        const size_t a = part.find_first_not_of(' ');
        const size_t b = part.find_last_not_of(' ');
        if (a != std::string::npos) out.push_back(part.substr(a, b - a + 1));
        start = bar + 1;
    }
    return out;
}

std::string JoinPath(const std::string &dir, const std::string &name) {
    if (!dir.empty() && dir[dir.size() - 1] == '/') return dir + name;
    return dir + "/" + name;
}

std::vector<size_t> AlternativeOrder::Order(const std::string &tree, size_t n) const {
    std::vector<size_t> out;
    size_t first = n;
    const std::map<std::string, size_t>::const_iterator it = by_tree_.find(tree);
    if (it != by_tree_.end() && it->second < n) first = it->second;
    else if (have_last_ && last_ < n) first = last_;
    if (first < n) out.push_back(first);
    for (size_t i = 0; i < n; ++i)
        if (i != first) out.push_back(i);
    return out;
}

void AlternativeOrder::Hit(const std::string &tree, size_t index) {
    by_tree_[tree] = index;
    have_last_ = true;
    last_ = index;
}

}  // namespace fdp
