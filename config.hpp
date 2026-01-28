#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <random>
#include <set>

// Network configuration parameters
struct Config {
    // Slot duration in milliseconds (default 1 second)
    static constexpr uint64_t kSlotDurationMs = 1000;
    
    // Number of additional data generators (K)
    // Nodes with indices [R, R+K] generate data
    static constexpr size_t kAdditionalGenerators = 0;
    
    // Chunk size in bytes (will be adjusted to fit MTU)
    static constexpr size_t kChunkSize = 1200;
    
    // Generated data size: 256 KB
    static constexpr size_t kDataSize = 256 * 1024;
    
    // Network MTU (Maximum Transmission Unit) for Ethernet
    static constexpr size_t kMTU = 1500;
    
    // UDP/IP header overhead (IP: 20 bytes, UDP: 8 bytes)
    static constexpr size_t kUdpIpOverhead = 28;
    
    // Maximum UDP payload size (MTU - IP header - UDP header)
    static constexpr size_t kMaxUdpPayload = kMTU - kUdpIpOverhead;  // 1472 bytes
    
    // Minimum fraction of chunks for recovery (1/3)
    // data_chunks / total_chunks = 1/3, so total = data * 3
    static constexpr size_t kRecoveryRatio = 3;
    
    // Statistics output interval (in milliseconds)
    static constexpr uint64_t kStatsIntervalMs = 60000;
    
    // Calculate current slot from timestamp
    static constexpr uint64_t calculate_slot(uint64_t timestamp_ms) {
        return timestamp_ms / kSlotDurationMs;
    }
    
    // Calculate first generator index for slot
    static constexpr size_t calculate_generator_start(uint64_t slot, size_t node_count) {
        return slot % node_count;
    }
    
    // Check if node is generator in given slot
    static bool is_generator(size_t node_index, uint64_t slot, size_t node_count, size_t additional_generators = kAdditionalGenerators) {
        size_t start = calculate_generator_start(slot, node_count);
        for (size_t i = 0; i <= additional_generators; ++i) {
            if ((start + i) % node_count == node_index) {
                return true;
            }
        }
        return false;
    }
    
    // Calculate number of data chunks from data size
    static constexpr size_t calculate_data_chunks(size_t data_size) {
        return (data_size + kChunkSize - 1) / kChunkSize;
    }
    
    // Calculate total number of chunks (data + parity)
    static constexpr size_t calculate_total_chunks(size_t data_chunks) {
        return data_chunks * kRecoveryRatio;
    }
    
    // Calculate recipient node index for chunk
    // Chunks are sent starting from next index from sender in round-robin
    static constexpr size_t calculate_target_node(size_t chunk_index, size_t sender_index, size_t node_count) {
        return (sender_index + 1 + chunk_index) % node_count;
    }
    
    // =============== Functions for Gossip mode ===============
    
    // Calculate list of neighbors for node in gossip mode
    // Neighbors are the next neighbours nodes in round-robin
    // Example: node_index=2, neighbours=2, node_count=8 -> {3, 4}
    // node_index=6, neighbours=3, node_count=8 -> {7, 0, 1}
    // IMPORTANT: neighbours_count must be <= node_count - 1, otherwise node can add itself
    static std::vector<size_t> calculate_neighbours(
        size_t node_index, 
        size_t neighbours_count, 
        size_t node_count
    ) {
        std::vector<size_t> result;
        
        // Limit neighbours_count to node_count - 1
        // to avoid adding own node and duplicating neighbors
        size_t max_neighbours = (node_count > 1) ? (node_count - 1) : 0;
        size_t actual_neighbours = std::min(neighbours_count, max_neighbours);
        
        result.reserve(actual_neighbours);
        
        for (size_t i = 1; i <= actual_neighbours; ++i) {
            size_t neighbour_idx = (node_index + i) % node_count;
            result.push_back(neighbour_idx);
        }
        
        return result;
    }
    
    // Select random targets from neighbors list
    // Uses seed based on slot for deterministic selection within round
    template<typename RNG>
    static std::vector<size_t> select_random_targets(
        const std::vector<size_t>& neighbours,
        size_t targets_count,
        RNG& rng
    ) {
        if (targets_count >= neighbours.size()) {
            return neighbours;
        }
        
        std::vector<size_t> result;
        result.reserve(targets_count);
        
        // Copy and shuffle
        std::vector<size_t> shuffled = neighbours;
        std::shuffle(shuffled.begin(), shuffled.end(), rng);
        
        // Take first targets_count elements
        for (size_t i = 0; i < targets_count; ++i) {
            result.push_back(shuffled[i]);
        }
        
        return result;
    }
    
    // Select targets with seed based on slot and node index
    static std::vector<size_t> select_targets_for_slot(
        const std::vector<size_t>& neighbours,
        size_t targets_count,
        uint64_t slot,
        size_t node_index
    ) {
        // Seed = slot * prime1 + node_index * prime2 for different seeds per node
        uint64_t seed = slot * 1000003ULL + node_index * 1000033ULL;
        std::mt19937_64 rng(seed);
        return select_random_targets(neighbours, targets_count, rng);
    }
    
    // Check if node_index is a neighbor of given_node
    static bool is_neighbour(
        size_t node_index,
        size_t given_node,
        size_t neighbours_count,
        size_t node_count
    ) {
        auto neighbours = calculate_neighbours(given_node, neighbours_count, node_count);
        return std::find(neighbours.begin(), neighbours.end(), node_index) != neighbours.end();
    }
};

