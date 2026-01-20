#pragma once

#include <vector>
#include <cstdint>
#include <cstring>

// Structure for data transmission in gossip mode (without erasure coding)
struct GossipData {
    uint64_t slot;           // Slot number
    uint32_t source_node;    // Index of node that created the data
    uint32_t original_size;  // Data size
    std::vector<uint8_t> data; // Full data (without splitting into chunks)
    
    // Serialize payload (without message type)
    std::vector<uint8_t> serialize_payload() const {
        // Format: slot(8) + source_node(4) + original_size(4) + data_size(4) + data
        size_t header_size = sizeof(uint64_t) + 3 * sizeof(uint32_t);
        std::vector<uint8_t> result(header_size + data.size());
        
        size_t offset = 0;
        
        std::memcpy(result.data() + offset, &slot, sizeof(slot));
        offset += sizeof(slot);
        
        std::memcpy(result.data() + offset, &source_node, sizeof(source_node));
        offset += sizeof(source_node);
        
        std::memcpy(result.data() + offset, &original_size, sizeof(original_size));
        offset += sizeof(original_size);
        
        uint32_t data_size = static_cast<uint32_t>(data.size());
        std::memcpy(result.data() + offset, &data_size, sizeof(data_size));
        offset += sizeof(data_size);
        
        if (!data.empty()) {
            std::memcpy(result.data() + offset, data.data(), data.size());
        }
        
        return result;
    }
    
    // Deserialize from network data (expects data with type prefix)
    static bool deserialize(const std::vector<uint8_t>& raw_data, GossipData& out) {
        // Skip first byte (message type)
        if (raw_data.size() < 1) {
            return false;
        }
        
        return deserialize_payload(raw_data, 1, out);
    }
    
    // Deserialize payload starting from specified offset
    static bool deserialize_payload(const std::vector<uint8_t>& raw_data, size_t offset, GossipData& out) {
        size_t header_size = sizeof(uint64_t) + 3 * sizeof(uint32_t);
        if (raw_data.size() < offset + header_size) {
            return false;
        }
        
        std::memcpy(&out.slot, raw_data.data() + offset, sizeof(out.slot));
        offset += sizeof(out.slot);
        
        std::memcpy(&out.source_node, raw_data.data() + offset, sizeof(out.source_node));
        offset += sizeof(out.source_node);
        
        std::memcpy(&out.original_size, raw_data.data() + offset, sizeof(out.original_size));
        offset += sizeof(out.original_size);
        
        uint32_t data_size;
        std::memcpy(&data_size, raw_data.data() + offset, sizeof(data_size));
        offset += sizeof(data_size);
        
        if (raw_data.size() < offset + data_size) {
            return false;
        }
        
        out.data.resize(data_size);
        if (data_size > 0) {
            std::memcpy(out.data.data(), raw_data.data() + offset, data_size);
        }
        
        return true;
    }
};
