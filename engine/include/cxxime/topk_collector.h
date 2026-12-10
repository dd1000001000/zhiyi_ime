// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TOPK_COLLECTOR_H_
#define CXXIME_TOPK_COLLECTOR_H_

#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cxxime/candidate.h>

namespace cxxime {

// Fixed-capacity collector that keeps the top-K candidates by frequency.
// Uses linear scan for min-replacement — no heap allocation beyond the
// internal vector.  K is typically small (< 100) so O(K) per offer() is fine.
class TopKCollector {
public:
    // `hashed`: texts found through a map (a large collector, the paging pool's: issue #57).
    explicit TopKCollector(size_t k, bool hashed = false) : k_(k), hashed_(hashed) {
        items_.reserve((std::min)(k, static_cast<size_t>(256)));
    }

    void offer(Candidate&& c) {
        if (k_ == 0) return;
        if (items_.size() < k_) {
            if (hashed_) index_[c.text] = items_.size();
            items_.push_back(std::move(c));
            return;
        }
        // Find the minimum-frequency item
        size_t min_i = 0;
        for (size_t i = 1; i < items_.size(); ++i) {
            if (items_[i].frequency < items_[min_i].frequency)
                min_i = i;
        }
        if (c.frequency > items_[min_i].frequency) {
            if (hashed_) {
                index_.erase(items_[min_i].text);
                index_[c.text] = min_i;
            }
            items_[min_i] = std::move(c);
        }
    }

    // offer(), telling what became of `c`: false when it was dropped. When it took the place of the
    // least frequent item, that item's text is moved to `*evicted` and `*replaced` is set.
    bool offer(Candidate&& c, std::string* evicted, bool* replaced) {
        *replaced = false;
        if (k_ == 0) return false;
        if (items_.size() < k_) {
            items_.push_back(std::move(c));
            return true;
        }
        size_t min_i = 0;
        for (size_t i = 1; i < items_.size(); ++i) {
            if (items_[i].frequency < items_[min_i].frequency)
                min_i = i;
        }
        if (!(c.frequency > items_[min_i].frequency)) return false;
        *evicted = std::move(items_[min_i].text);
        *replaced = true;
        items_[min_i] = std::move(c);
        return true;
    }

    // Like offer(), but an item with the same text keeps the higher frequency.
    void offer_unique(Candidate&& c) {
        if (hashed_) {
            const auto found = index_.find(c.text);
            if (found != index_.end()) {
                if (c.frequency > items_[found->second].frequency) items_[found->second] = std::move(c);
                return;
            }
            offer(std::move(c));
            return;
        }
        for (auto& item : items_) {
            if (item.text == c.text) {
                if (c.frequency > item.frequency) item = std::move(c);
                return;
            }
        }
        offer(std::move(c));
    }

    bool contains(const std::string& text) const {
        if (hashed_) return index_.count(text) != 0;
        for (const auto& item : items_) {
            if (item.text == text) return true;
        }
        return false;
    }

    size_t size() const { return items_.size(); }
    bool full() const { return k_ > 0 && items_.size() >= k_; }
    const std::vector<Candidate>& items() const { return items_; }

    // Sort by frequency descending and move results out.
    std::vector<Candidate> finish() {
        std::sort(items_.begin(), items_.end(),
            [](const Candidate& a, const Candidate& b) {
                return a.frequency > b.frequency;
            });
        index_.clear();
        return std::move(items_);
    }

private:
    size_t k_;
    bool hashed_ = false;
    std::vector<Candidate> items_;
    std::unordered_map<std::string, size_t> index_;  // hashed_: text -> position in items_
};

} // namespace cxxime

#endif // CXXIME_TOPK_COLLECTOR_H_
