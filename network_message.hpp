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
using NetworkMessage = std::variant<NetData, GossipData>;

// Class for working with network messages
class NetworkMessageCodec {
public:
    // Serialize message
    // Format: [MessageType:1 byte][payload]
    static std::vector<uint8_t> serialize(const NetworkMessage& message) {
        return std::visit([](const auto& msg) {
            return serialize_impl(msg);
        }, message);
    }
    
    // Deserialize message
    static std::optional<NetworkMessage> deserialize(const std::vector<uint8_t>& data) {
        if (data.empty()) {
            return std::nullopt;
        }
        
        MessageType type = static_cast<MessageType>(data[0]);
        
        switch (type) {
            case MessageType::ErasureCoded: {
                NetData net_data;
                if (NetData::deserialize(data, net_data)) {
                    return NetworkMessage(std::move(net_data));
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
    // Serialize NetData
    static std::vector<uint8_t> serialize_impl(const NetData& net_data) {
        // Format: [MessageType:1][NetData payload]
        auto payload = net_data.serialize_payload();
        
        std::vector<uint8_t> result;
        result.reserve(1 + payload.size());
        
        result.push_back(static_cast<uint8_t>(MessageType::ErasureCoded));
        result.insert(result.end(), payload.begin(), payload.end());
        
        return result;
    }
    
    // Serialize GossipData
    static std::vector<uint8_t> serialize_impl(const GossipData& gossip_data) {
        // Format: [MessageType:1][GossipData payload]
        auto payload = gossip_data.serialize_payload();
        
        std::vector<uint8_t> result;
        result.reserve(1 + payload.size());
        
        result.push_back(static_cast<uint8_t>(MessageType::Gossip));
        result.insert(result.end(), payload.begin(), payload.end());
        
        return result;
    }
};
