#pragma once

#include "node.hpp"
#include <vector>
#include <optional>

// Network operation mode
enum class NetworkMode {
    ErasureCoding,  // Mode with erasure coding (default)
    Gossip          // Gossip mode without erasure coding
};

// Gossip mode parameters
struct GossipConfig {
    size_t neighbours;  // Number of neighbors (next neighbours peers in round-robin)
    size_t targets;     // Number of peers from neighbours for sending (must be < neighbours)
};

struct InstanceContext {
    std::vector<Node> nodes;
    size_t current_index;
    NetworkMode mode = NetworkMode::ErasureCoding;
    std::optional<GossipConfig> gossip_config;  // Gossip settings (if mode == Gossip)
    bool use_bitfields = false;  // Enable bitfield mode (new mode from commit e73906dd)
    size_t additional_generators = 0;  // Number of additional data generators (K)
    size_t data_size = 256 * 1024;  // Data size in bytes (default: 256 KB)
};

