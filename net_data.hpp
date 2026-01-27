#pragma once

#include <vector>
#include <cstdint>
#include <cstring>
#include "bitfield.hpp"

// Structure for transmitting shards over network (ec-cpp)
struct NetData {
    uint64_t slot;           // Slot number
    uint32_t source_node;    // Index of node that created the data
    uint32_t shard_index;    // Shard index in the original shards array (0, 1, 2, ...)
    uint32_t total_shards;   // Total number of shards (n_validators)
    std::vector<uint8_t> shard_data; // Shard data
    Bitfield available_chunks; // Bitfield indicating which chunks are available at this node
    
    // Serialize payload (without message type)
    std::vector<uint8_t> serialize_payload() const {
        // Format: slot(8) + source_node(4) + shard_index(4) + total_shards(4) + shard_size(4) + shard_data + bitfield_size(4) + bitfield_data
        size_t header_size = sizeof(uint64_t) + 3 * sizeof(uint32_t) + sizeof(uint32_t);
        auto bitfield_data = available_chunks.serialize();
        uint32_t bitfield_size = static_cast<uint32_t>(bitfield_data.size());
        
        std::vector<uint8_t> result(header_size + shard_data.size() + sizeof(uint32_t) + bitfield_data.size());
        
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
        
        uint32_t shard_size = static_cast<uint32_t>(shard_data.size());
        std::memcpy(result.data() + offset, &shard_size, sizeof(shard_size));
        offset += sizeof(shard_size);
        
        std::memcpy(result.data() + offset, shard_data.data(), shard_data.size());
        offset += shard_data.size();
        
        // Serialize bitfield
        std::memcpy(result.data() + offset, &bitfield_size, sizeof(bitfield_size));
        offset += sizeof(bitfield_size);
        
        std::memcpy(result.data() + offset, bitfield_data.data(), bitfield_data.size());
        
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
        size_t header_size = sizeof(uint64_t) + 3 * sizeof(uint32_t) + sizeof(uint32_t);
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
        
        uint32_t shard_size;
        std::memcpy(&shard_size, data.data() + offset, sizeof(shard_size));
        offset += sizeof(shard_size);
        
        if (data.size() < offset + shard_size) {
            return false;
        }
        
        out.shard_data.resize(shard_size);
        std::memcpy(out.shard_data.data(), data.data() + offset, shard_size);
        offset += shard_size;
        
        // Deserialize bitfield
        if (data.size() < offset + sizeof(uint32_t)) {
            // Old format without bitfield - create empty bitfield
            out.available_chunks = Bitfield(out.total_shards);
            return true;
        }
        
        uint32_t bitfield_size;
        std::memcpy(&bitfield_size, data.data() + offset, sizeof(bitfield_size));
        offset += sizeof(bitfield_size);
        
        if (data.size() < offset + bitfield_size) {
            return false;
        }
        
        std::vector<uint8_t> bitfield_data(bitfield_size);
        std::memcpy(bitfield_data.data(), data.data() + offset, bitfield_size);
        
        if (!Bitfield::deserialize(bitfield_data, out.available_chunks)) {
            // If deserialization fails, create empty bitfield
            out.available_chunks = Bitfield(out.total_shards);
        }
        
        return true;
    }
};

