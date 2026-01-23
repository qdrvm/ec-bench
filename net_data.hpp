#pragma once

#include <vector>
#include <cstdint>
#include <cstring>

// Structure for transmitting shards over network (ec-cpp)
struct NetData {
    uint64_t slot;           // Slot number
    uint32_t source_node;    // Index of node that created the data
    uint32_t shard_index;    // Shard index in the original shards array (0, 1, 2, ...)
    uint32_t total_shards;   // Total number of shards (n_validators)
    uint32_t recovery_threshold; // Minimum number of shards for recovery (k)
    uint32_t original_size;  // Original data size
    std::vector<uint8_t> shard_data; // Shard data
    
    // Serialize payload (without message type)
    std::vector<uint8_t> serialize_payload() const {
        // Format: slot(8) + source_node(4) + shard_index(4) + total_shards(4) + 
        //         recovery_threshold(4) + original_size(4) + shard_size(4) + shard_data
        size_t header_size = sizeof(uint64_t) + 5 * sizeof(uint32_t) + sizeof(uint32_t);
        std::vector<uint8_t> result(header_size + shard_data.size());
        
        size_t offset = 0;
        
        // Copy fields to buffer
        std::memcpy(result.data() + offset, &slot, sizeof(slot));
        offset += sizeof(slot);
        
        std::memcpy(result.data() + offset, &source_node, sizeof(source_node));
        offset += sizeof(source_node);
        
        std::memcpy(result.data() + offset, &shard_index, sizeof(shard_index));
        offset += sizeof(shard_index);
        
        std::memcpy(result.data() + offset, &total_shards, sizeof(total_shards));
        offset += sizeof(total_shards);
        
        std::memcpy(result.data() + offset, &recovery_threshold, sizeof(recovery_threshold));
        offset += sizeof(recovery_threshold);
        
        std::memcpy(result.data() + offset, &original_size, sizeof(original_size));
        offset += sizeof(original_size);
        
        uint32_t shard_size = static_cast<uint32_t>(shard_data.size());
        std::memcpy(result.data() + offset, &shard_size, sizeof(shard_size));
        offset += sizeof(shard_size);
        
        std::memcpy(result.data() + offset, shard_data.data(), shard_data.size());
        
        return result;
    }
    
    // Deserialize from network data (expects data with type prefix)
    static bool deserialize(const std::vector<uint8_t>& data, NetData& out) {
        // Skip first byte (message type)
        if (data.size() < 1) {
            return false;
        }
        
        return deserialize_payload(data, 1, out);
    }
    
    // Deserialize payload starting from specified offset
    static bool deserialize_payload(const std::vector<uint8_t>& data, size_t offset, NetData& out) {
        size_t header_size = sizeof(uint64_t) + 5 * sizeof(uint32_t) + sizeof(uint32_t);
        if (data.size() < offset + header_size) {
            return false;
        }
        
        std::memcpy(&out.slot, data.data() + offset, sizeof(out.slot));
        offset += sizeof(out.slot);
        
        std::memcpy(&out.source_node, data.data() + offset, sizeof(out.source_node));
        offset += sizeof(out.source_node);
        
        std::memcpy(&out.shard_index, data.data() + offset, sizeof(out.shard_index));
        offset += sizeof(out.shard_index);
        
        std::memcpy(&out.total_shards, data.data() + offset, sizeof(out.total_shards));
        offset += sizeof(out.total_shards);
        
        std::memcpy(&out.recovery_threshold, data.data() + offset, sizeof(out.recovery_threshold));
        offset += sizeof(out.recovery_threshold);
        
        std::memcpy(&out.original_size, data.data() + offset, sizeof(out.original_size));
        offset += sizeof(out.original_size);
        
        uint32_t shard_size;
        std::memcpy(&shard_size, data.data() + offset, sizeof(shard_size));
        offset += sizeof(shard_size);
        
        if (data.size() < offset + shard_size) {
            return false;
        }
        
        out.shard_data.resize(shard_size);
        std::memcpy(out.shard_data.data(), data.data() + offset, shard_size);
        
        return true;
    }
};

