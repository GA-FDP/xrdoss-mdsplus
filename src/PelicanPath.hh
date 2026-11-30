#ifndef FDP_PELICANPATH_HH
#define FDP_PELICANPATH_HH

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace fdp {

enum TreeFileType { kTreeFile = 1, kNciFile = 2, kDataFile = 3 };

// "<tree>_<shot>.<ext>" exactly as treeshr's generate_fullpath builds it.
// Empty for a type that is not a tree file (e.g. TREE_DIRECTORY).
std::string TreeFileName(const std::string &tree, int shot, int type);

// One search-path entry may hold several object directories joined by '|'.
std::vector<std::string> SplitAlternatives(const std::string &paths);

std::string JoinPath(const std::string &dir, const std::string &name);

// Which alternative to try first. MDSplus walks ';' entries itself, in order;
// with '|' the transport owns the order, and in a big tree (d3d: ~70 subtrees)
// trying last time's winner first turns most opens into one round trip.
class AlternativeOrder {
public:
    std::vector<size_t> Order(const std::string &tree, size_t n) const;
    void Hit(const std::string &tree, size_t index);

private:
    std::map<std::string, size_t> by_tree_;
    bool have_last_ = false;
    size_t last_ = 0;
};

}  // namespace fdp

#endif
