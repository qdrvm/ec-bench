#pragma once

#include "net_data.hpp"
#include "gossip_data.hpp"
#include <variant>
#include <vector>
#include <cstdint>
#include <cstring>
#include <optional>

// Network message type
enum class MessageType : uint8_t {
    ErasureCoded = 0x01,  // Message with erasure coding (NetData)
    Gossip = 0x02         // Gossip message (GossipData)
};

// Variant for all network message types
// Supports both old (without bitfields) and new (with bitfields) NetData formats
using NetworkMessage = std::variant<NetDataOld, NetDataNew, GossipData>;

// Class for working with network messages
class NetworkMessageCodec {
public:
    // Serialize message
    // Format: [MessageType:1 byte][payload]
    // use_bitfields parameter controls which NetData format to use
    static std::vector<uint8_t> serialize(const NetworkMessage& message, bool use_bitfields = true) {
        return std::visit([use_bitfields](const auto& msg) {
            return serialize_impl(msg, use_bitfields);
        }, message);
    }
    
    // Deserialize message
    // Automatically detects format (old or new) based on data
    static std::optional<NetworkMessage> deserialize(const std::vector<uint8_t>& data) {
        if (data.empty()) {
            return std::nullopt;
        }
        
        MessageType type = static_cast<MessageType>(data[0]);
        
        switch (type) {
            case MessageType::ErasureCoded: {
                // Try to deserialize as old format first (without bitfields)
                // Old format: slot(8) + source_node(4) + shard_index(4) + total_shards(4) + shard_size(4) + shard_data
                // New format: same + bitfield_size(4) + bitfield_data
                size_t min_old_size = 1 + 8 + 4 + 4 + 4 + 4;  // type + header + shard_size
                if (data.size() < min_old_size) {
                    return std::nullopt;
                }
                
                // Read shard_size to determine data size
                uint32_t shard_size;
                std::memcpy(&shard_size, data.data() + 1 + 8 + 4 + 4 + 4, sizeof(shard_size));
                size_t expected_old_size = min_old_size + shard_size;
                
                // Check if there's more data (bitfield)
                if (data.size() >= expected_old_size + sizeof(uint32_t)) {
                    // Likely new format with bitfield
                    NetDataNew net_data_new;
                    if (NetDataNew::deserialize_payload(data, 1, net_data_new)) {
                        return NetworkMessage(std::move(net_data_new));
                    }
                }
                
                // Try old format (without bitfields)
                NetDataOld net_data_old;
                if (NetDataOld::deserialize_payload(data, 1, net_data_old)) {
                    return NetworkMessage(std::move(net_data_old));
                }
                
                return std::nullopt;
            }
            
            case MessageType::Gossip: {
                GossipData gossip_data;
                if (GossipData::deserialize(data, gossip_data)) {
                    return NetworkMessage(std::move(gossip_data));
                }
                return std::nullopt;
            }
            
            default:
                return std::nullopt;
        }
    }
    
    // Get message type from serialized data
    static std::optional<MessageType> get_message_type(const std::vector<uint8_t>& data) {
        if (data.empty()) {
            return std::nullopt;
        }
        
        uint8_t type_byte = data[0];
        if (type_byte == static_cast<uint8_t>(MessageType::ErasureCoded) ||
            type_byte == static_cast<uint8_t>(MessageType::Gossip)) {
            return static_cast<MessageType>(type_byte);
        }
        
        return std::nullopt;
    }
    
    // Check message type
    static bool is_erasure_coded(const std::vector<uint8_t>& data) {
        auto type = get_message_type(data);
        return type && *type == MessageType::ErasureCoded;
    }
    
    static bool is_gossip(const std::vector<uint8_t>& data) {
        auto type = get_message_type(data);
        return type && *type == MessageType::Gossip;
    }

private:
    // Serialize NetDataOld
    static std::vector<uint8_t> serialize_impl(const NetDataOld& net_data, bool /*use_bitfields*/) {
        // Format: [MessageType:1][NetData payload]
        auto payload = net_data.serialize_payload();
        
        std::vector<uint8_t> result;
        result.reserve(1 + payload.size());
        
        result.push_back(static_cast<uint8_t>(MessageType::ErasureCoded));
        result.insert(result.end(), payload.begin(), payload.end());
        
        return result;
    }
    
    // Serialize NetDataNew
    static std::vector<uint8_t> serialize_impl(const NetDataNew& net_data, bool /*use_bitfields*/) {
        // Format: [MessageType:1][NetData payload]
        auto payload = net_data.serialize_payload();
        
        std::vector<uint8_t> result;
        result.reserve(1 + payload.size());
        
        result.push_back(static_cast<uint8_t>(MessageType::ErasureCoded));
        result.insert(result.end(), payload.begin(), payload.end());
        
        return result;
    }
    
    // Serialize GossipData
    static std::vector<uint8_t> serialize_impl(const GossipData& gossip_data, bool /*use_bitfields*/) {
        // Format: [MessageType:1][GossipData payload]
        auto payload = gossip_data.serialize_payload();
        
        std::vector<uint8_t> result;
        result.reserve(1 + payload.size());
        
        result.push_back(static_cast<uint8_t>(MessageType::Gossip));
        result.insert(result.end(), payload.begin(), payload.end());
        
        return result;
    }
};
