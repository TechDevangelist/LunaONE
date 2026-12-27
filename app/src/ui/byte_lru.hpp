// SPDX-License-Identifier: GPL-3.0-only
// A cache bounded by the bytes it holds, least recently used first out. The
// interface keeps its decoded artwork, its resized pictures and its GPU
// textures in these, so that browsing a large library does not make memory
// climb with the number of games seen.
#pragma once

#include <cstddef>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>

namespace lunanx::ui
{

template<class Value>
class ByteLru
{
  public:
    explicit ByteLru(std::size_t budget = 0) : budget_(budget) {}
    ByteLru(const ByteLru&) = delete;
    ByteLru& operator=(const ByteLru&) = delete;
    ~ByteLru() { Clear(); }

    // Called for each entry that leaves, before it is destroyed: a GPU
    // texture is released there.
    std::function<void(const std::string& key, Value& value)> on_evict;

    std::size_t Budget() const { return budget_; }
    std::size_t Bytes() const { return bytes_; }
    std::size_t Size() const { return index_.size(); }
    bool Contains(const std::string& key) const { return index_.contains(key); }

    // A new budget takes effect at once.
    void SetBudget(std::size_t budget)
    {
        budget_ = budget;
        Trim();
    }

    // The value, now the most recently used; null when absent.
    Value* Find(const std::string& key)
    {
        const auto found = index_.find(key);
        if (found == index_.end()) return nullptr;
        entries_.splice(entries_.begin(), entries_, found->second);
        return &found->second->value;
    }

    // The value without changing the order.
    const Value* Peek(const std::string& key) const
    {
        const auto found = index_.find(key);
        return found == index_.end() ? nullptr : &found->second->value;
    }

    // Keeps the value as the most recently used, replacing one under the same
    // key. With `trim`, older entries leave until the budget holds again; the
    // new one stays even when it alone is over the budget, so that what is
    // on screen is always drawn.
    Value& Put(const std::string& key, Value value, std::size_t bytes, bool trim = true)
    {
        Erase(key);
        entries_.push_front(Entry {key, std::move(value), bytes});
        index_[key] = entries_.begin();
        bytes_ += bytes;
        if (trim) Trim();
        return entries_.front().value;
    }

    void Erase(const std::string& key)
    {
        const auto found = index_.find(key);
        if (found == index_.end()) return;
        Evict(found->second);
    }

    // Down to the budget, the least recently used first, always keeping the
    // most recent entry.
    void Trim()
    {
        while (bytes_ > budget_ && entries_.size() > 1) Evict(std::prev(entries_.end()));
    }

    void Clear()
    {
        while (!entries_.empty()) Evict(std::prev(entries_.end()));
    }

    // Each key, most recently used first.
    template<class Visit>
    void ForEach(Visit visit) const
    {
        for (const auto& entry : entries_) visit(entry.key, entry.value, entry.bytes);
    }

  private:
    struct Entry
    {
        std::string key;
        Value value;
        std::size_t bytes;
    };
    using Iterator = typename std::list<Entry>::iterator;

    void Evict(Iterator entry)
    {
        if (on_evict) on_evict(entry->key, entry->value);
        bytes_ -= entry->bytes;
        index_.erase(entry->key);
        entries_.erase(entry);
    }

    std::size_t budget_;
    std::size_t bytes_ = 0;
    std::list<Entry> entries_;
    std::unordered_map<std::string, Iterator> index_;
};

} // namespace lunanx::ui
