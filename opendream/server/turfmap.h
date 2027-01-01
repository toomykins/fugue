// The look of each turf, by place: four bytes a turf, as a level can have a quarter of a million.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

class TurfMap {
public:
    // 0: none. x and y are not negative.
    uint32_t& at(int x, int y, int z) {
        Level& l = levels_[z];
        if (x >= l.w || y >= l.h) l.grow(std::max(l.w, (x | 63) + 1), std::max(l.h, (y | 63) + 1));
        return l.looks[size_t(y) * size_t(l.w) + size_t(x)];
    }
    uint32_t get(int x, int y, int z) const {
        auto it = levels_.find(z);
        if (it == levels_.end() || x < 0 || y < 0 || x >= it->second.w || y >= it->second.h) return 0;
        return it->second.looks[size_t(y) * size_t(it->second.w) + size_t(x)];
    }
    template <class F>
    void each(F f) const {
        for (auto& [z, l] : levels_)
            for (size_t i = 0; i < l.looks.size(); i++)
                if (l.looks[i]) f(int(i % size_t(l.w)), int(i / size_t(l.w)), z);
    }
    void clear() { levels_.clear(); }

private:
    struct Level {
        int w = 0, h = 0;
        std::vector<uint32_t> looks;
        void grow(int nw, int nh) {
            std::vector<uint32_t> n(size_t(nw) * size_t(nh));
            for (int y = 0; y < h; y++) std::copy_n(looks.begin() + ptrdiff_t(y) * w, w, n.begin() + ptrdiff_t(y) * nw);
            looks.swap(n);
            w = nw, h = nh;
        }
    };
    std::map<int, Level> levels_;
};
