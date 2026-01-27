#pragma once

#include <cstdint>
#include <vector>
#include <cstring>
#include <cassert>

// Bitfield structure for tracking chunks
// Stores bits in uint64_t array
class Bitfield {
public:
    // Constructor: create bitfield with specified number of bits
    explicit Bitfield(size_t num_bits) 
        : num_bits_(num_bits)
        , data_((num_bits + 63) / 64, 0) {  // Round up to nearest 64-bit word
    }
    
    // Default constructor: empty bitfield
    Bitfield() : num_bits_(0), data_() {
    }
    
    // Copy constructor
    Bitfield(const Bitfield& other) = default;
    
    // Move constructor
    Bitfield(Bitfield&& other) noexcept = default;
    
    // Copy assignment
    Bitfield& operator=(const Bitfield& other) = default;
    
    // Move assignment
    Bitfield& operator=(Bitfield&& other) noexcept = default;
    
    // Get number of bits
    size_t size() const {
        return num_bits_;
    }
    
    // Set bit at index (0-based)
    void set(size_t index) {
        if (index >= num_bits_) {
            return;  // Out of bounds, ignore
        }
        size_t word_idx = index / 64;
        size_t bit_idx = index % 64;
        data_[word_idx] |= (1ULL << bit_idx);
    }
    
    // Check if bit at index is set
    bool check(size_t index) const {
        if (index >= num_bits_) {
            return false;  // Out of bounds
        }
        size_t word_idx = index / 64;
        size_t bit_idx = index % 64;
        return (data_[word_idx] & (1ULL << bit_idx)) != 0;
    }
    
    // Merge with another bitfield using OR operation
    // Both bitfields must have the same size
    void merge(const Bitfield& other) {
        if (num_bits_ != other.num_bits_) {
            return;  // Size mismatch, ignore
        }
        
        for (size_t i = 0; i < data_.size(); ++i) {
            data_[i] |= other.data_[i];
        }
    }
    
    // Clear all bits
    void clear() {
        for (size_t i = 0; i < data_.size(); ++i) {
            data_[i] = 0;
        }
    }
    
    // Count number of set bits
    size_t count() const {
        size_t result = 0;
        for (size_t i = 0; i < data_.size(); ++i) {
            result += __builtin_popcountll(data_[i]);
        }
        // Handle partial last word
        if (num_bits_ % 64 != 0) {
            size_t last_word_bits = num_bits_ % 64;
            uint64_t mask = (1ULL << last_word_bits) - 1;
            result -= __builtin_popcountll(data_.back() & ~mask);
        }
        return result;
    }
    
    // Check if all bits are set (up to num_bits_)
    bool all_set() const {
        if (num_bits_ == 0) {
            return true;
        }
        
        // Check full words
        for (size_t i = 0; i < data_.size() - 1; ++i) {
            if (data_[i] != UINT64_MAX) {
                return false;
            }
        }
        
        // Check last word
        size_t last_word_bits = num_bits_ % 64;
        if (last_word_bits == 0) {
            return data_.back() == UINT64_MAX;
        } else {
            uint64_t mask = (1ULL << last_word_bits) - 1;
            return (data_.back() & mask) == mask;
        }
    }
    
    // Serialize to byte array
    std::vector<uint8_t> serialize() const {
        size_t num_bytes = (num_bits_ + 7) / 8;  // Round up to bytes
        std::vector<uint8_t> result(num_bytes + sizeof(size_t), 0);
        
        // First store num_bits_
        std::memcpy(result.data(), &num_bits_, sizeof(num_bits_));
        
        // Then store data
        std::memcpy(result.data() + sizeof(size_t), data_.data(), num_bytes);
        
        return result;
    }
    
    // Deserialize from byte array
    static bool deserialize(const std::vector<uint8_t>& data, Bitfield& out) {
        if (data.size() < sizeof(size_t)) {
            return false;
        }
        
        size_t num_bits;
        std::memcpy(&num_bits, data.data(), sizeof(size_t));
        
        size_t num_bytes = (num_bits + 7) / 8;
        if (data.size() < sizeof(size_t) + num_bytes) {
            return false;
        }
        
        out = Bitfield(num_bits);
        std::memcpy(out.data_.data(), data.data() + sizeof(size_t), num_bytes);
        
        return true;
    }
    
    // Equality operator
    bool operator==(const Bitfield& other) const {
        if (num_bits_ != other.num_bits_) {
            return false;
        }
        return data_ == other.data_;
    }
    
    // Inequality operator
    bool operator!=(const Bitfield& other) const {
        return !(*this == other);
    }

private:
    size_t num_bits_;
    std::vector<uint64_t> data_;
};
