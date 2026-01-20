#include <iostream>
#include <cassert>
#include <cstring>
#include <vector>
#include <random>
#include <set>
#include <algorithm>
#include "config.hpp"
#include "net_data.hpp"
#include "gossip_data.hpp"
#include "network_message.hpp"
#include "routing.hpp"
#include "instance_context.hpp"
#include <ec-cpp/ec-cpp.hpp>

// Simple test framework
#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "Running test: " << #name << "... "; \
    try { \
        test_##name(); \
        std::cout << "PASSED" << std::endl; \
    } catch (const std::exception& e) { \
        std::cout << "FAILED: " << e.what() << std::endl; \
        failed_tests++; \
    } \
    total_tests++; \
} while(0)

#define ASSERT_EQ(a, b) do { \
    if ((a) != (b)) { \
        throw std::runtime_error(std::string("Assertion failed: ") + \
            std::to_string(a) + " != " + std::to_string(b)); \
    } \
} while(0)

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        throw std::runtime_error("Assertion failed: condition is false"); \
    } \
} while(0)

int total_tests = 0;
int failed_tests = 0;

// =============== Config Tests ===============

TEST(calculate_slot) {
    // Slot = timestamp_ms / slot_duration_ms
    ASSERT_EQ(Config::calculate_slot(0), 0);
    ASSERT_EQ(Config::calculate_slot(500), 0);
    ASSERT_EQ(Config::calculate_slot(999), 0);
    ASSERT_EQ(Config::calculate_slot(1000), 1);
    ASSERT_EQ(Config::calculate_slot(1500), 1);
    ASSERT_EQ(Config::calculate_slot(2000), 2);
    ASSERT_EQ(Config::calculate_slot(10000), 10);
}

TEST(calculate_generator_start) {
    // R = S % N
    ASSERT_EQ(Config::calculate_generator_start(0, 8), 0);
    ASSERT_EQ(Config::calculate_generator_start(1, 8), 1);
    ASSERT_EQ(Config::calculate_generator_start(7, 8), 7);
    ASSERT_EQ(Config::calculate_generator_start(8, 8), 0);
    ASSERT_EQ(Config::calculate_generator_start(9, 8), 1);
    ASSERT_EQ(Config::calculate_generator_start(15, 8), 7);
    ASSERT_EQ(Config::calculate_generator_start(16, 8), 0);
}

TEST(is_generator) {
    // With K=0 only one node generates data in each slot
    // Node i generates in slot S if i == S % N
    
    size_t node_count = 8;
    
    // Slot 0: node 0 generates
    ASSERT_TRUE(Config::is_generator(0, 0, node_count));
    ASSERT_TRUE(!Config::is_generator(1, 0, node_count));
    ASSERT_TRUE(!Config::is_generator(7, 0, node_count));
    
    // Slot 3: node 3 generates
    ASSERT_TRUE(!Config::is_generator(0, 3, node_count));
    ASSERT_TRUE(Config::is_generator(3, 3, node_count));
    
    // Slot 8: node 0 generates (8 % 8 = 0)
    ASSERT_TRUE(Config::is_generator(0, 8, node_count));
    
    // Slot 10: node 2 generates (10 % 8 = 2)
    ASSERT_TRUE(Config::is_generator(2, 10, node_count));
}

TEST(calculate_target_node) {
    // Example: index 5, 4 chunks, 8 nodes
    // chunk 0 -> node 6, chunk 1 -> node 7, chunk 2 -> node 0, chunk 3 -> node 1
    
    size_t sender_index = 5;
    size_t node_count = 8;
    
    ASSERT_EQ(Config::calculate_target_node(0, sender_index, node_count), 6);
    ASSERT_EQ(Config::calculate_target_node(1, sender_index, node_count), 7);
    ASSERT_EQ(Config::calculate_target_node(2, sender_index, node_count), 0);
    ASSERT_EQ(Config::calculate_target_node(3, sender_index, node_count), 1);
    
    // Another example: index 0, 3 chunks, 5 nodes
    // chunk 0 -> node 1, chunk 1 -> node 2, chunk 2 -> node 3
    sender_index = 0;
    node_count = 5;
    
    ASSERT_EQ(Config::calculate_target_node(0, sender_index, node_count), 1);
    ASSERT_EQ(Config::calculate_target_node(1, sender_index, node_count), 2);
    ASSERT_EQ(Config::calculate_target_node(2, sender_index, node_count), 3);
    ASSERT_EQ(Config::calculate_target_node(3, sender_index, node_count), 4);
    ASSERT_EQ(Config::calculate_target_node(4, sender_index, node_count), 0); // wrap around
}

// =============== EC-CPP Tests ===============

TEST(ec_cpp_basic) {
    // Simple ec-cpp test: encoding and decoding
    constexpr size_t n_validators = 6;
    
    std::vector<uint8_t> data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    
    auto create_result = ec_cpp::create(n_validators);
    ASSERT_TRUE(!ec_cpp::resultHasError(create_result));
    
    auto encoder = ec_cpp::resultGetValue(std::move(create_result));
    
    auto encode_result = encoder.encode(ec_cpp::Slice<uint8_t>{data.data(), data.size()});
    ASSERT_TRUE(!ec_cpp::resultHasError(encode_result));
    
    auto shards = ec_cpp::resultGetValue(std::move(encode_result));
    ASSERT_EQ(shards.size(), n_validators);
    
    // Decode from all shards
    auto decode_result = encoder.reconstruct(shards);
    ASSERT_TRUE(!ec_cpp::resultHasError(decode_result));
    
    auto recovered = ec_cpp::resultGetValue(std::move(decode_result));
    
    // Trim padding
    if (recovered.size() > data.size()) {
        recovered.resize(data.size());
    }
    
    ASSERT_EQ(recovered.size(), data.size());
    ASSERT_TRUE(recovered == data);
}

TEST(ec_cpp_recovery_threshold) {
    // Test: recovery with minimum number of shards
    constexpr size_t n_validators = 10;
    
    // Get recovery threshold
    auto threshold_result = ec_cpp::getRecoveryThreshold(n_validators);
    ASSERT_TRUE(!ec_cpp::resultHasError(threshold_result));
    
    size_t recovery_threshold = ec_cpp::resultGetValue(std::move(threshold_result));
    
    // Create test data
    std::vector<uint8_t> data(100);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    // Encode
    auto create_result = ec_cpp::create(n_validators);
    auto encoder = ec_cpp::resultGetValue(std::move(create_result));
    
    auto encode_result = encoder.encode(ec_cpp::Slice<uint8_t>{data.data(), data.size()});
    auto all_shards = ec_cpp::resultGetValue(std::move(encode_result));
    
    // Create vector with only recovery_threshold shards
    std::vector<std::vector<uint8_t>> partial_shards(n_validators);
    for (size_t i = 0; i < recovery_threshold; ++i) {
        partial_shards[i] = all_shards[i];
    }
    
    // Decode
    auto decode_result = encoder.reconstruct(partial_shards);
    ASSERT_TRUE(!ec_cpp::resultHasError(decode_result));
    
    auto recovered = ec_cpp::resultGetValue(std::move(decode_result));
    if (recovered.size() > data.size()) {
        recovered.resize(data.size());
    }
    
    ASSERT_EQ(recovered.size(), data.size());
    ASSERT_TRUE(recovered == data);
}

// =============== NetData Serialization Tests ===============

TEST(netdata_serialization) {
    NetData original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.recovery_threshold = 4;
    original.original_size = 1048576;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    
    // Serialize via NetworkMessageCodec
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message);
    
    // Check message type
    auto msg_type = NetworkMessageCodec::get_message_type(serialized);
    ASSERT_TRUE(msg_type.has_value());
    ASSERT_TRUE(*msg_type == MessageType::ErasureCoded);
    
    // Deserialize
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Check that it's NetData
    ASSERT_TRUE(std::holds_alternative<NetData>(*deserialized_msg));
    
    const NetData& deserialized = std::get<NetData>(*deserialized_msg);
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_EQ(deserialized.recovery_threshold, original.recovery_threshold);
    ASSERT_EQ(deserialized.original_size, original.original_size);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
}

// =============== Routing Tests ===============

TEST(routing_encode) {
    constexpr size_t n_validators = 8;
    Routing routing(n_validators);
    
    std::vector<uint8_t> data(250);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i);
    }
    
    auto shards = routing.encode_data(data, 42, 5);
    
    // Should be n_validators shards
    ASSERT_EQ(shards.size(), n_validators);
    
    // Check metadata
    for (size_t i = 0; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].slot, 42);
        ASSERT_EQ(shards[i].source_node, 5);
        ASSERT_EQ(shards[i].shard_index, static_cast<uint32_t>(i));
        ASSERT_EQ(shards[i].total_shards, n_validators);
        ASSERT_EQ(shards[i].original_size, 250);
    }
}

// =============== Integration Test ===============

TEST(full_integration) {
    // Full integration test: generation, encoding, decoding
    constexpr size_t n_validators = 10;
    
    // Simulate data as in DataSource
    std::vector<uint8_t> test_data(Config::kDataSize);
    uint32_t* data_ptr = reinterpret_cast<uint32_t*>(test_data.data());
    size_t word_count = Config::kDataSize / sizeof(uint32_t);
    for (size_t i = 0; i < word_count; ++i) {
        data_ptr[i] = static_cast<uint32_t>(i);
    }
    
    // Use Routing for encoding
    Routing routing(n_validators);
    auto shards = routing.encode_data(test_data, 1, 0);
    
    ASSERT_EQ(shards.size(), n_validators);
    
    // Get recovery threshold
    auto threshold_result = ec_cpp::getRecoveryThreshold(n_validators);
    size_t recovery_threshold = ec_cpp::resultGetValue(std::move(threshold_result));
    
    // Simulate loss of some shards (keep only recovery_threshold)
    std::vector<std::vector<uint8_t>> available_shards(n_validators);
    for (size_t i = 0; i < recovery_threshold; ++i) {
        available_shards[shards[i].shard_index] = shards[i].shard_data;
    }
    
    // Create decoder
    auto create_result = ec_cpp::create(n_validators);
    auto encoder = ec_cpp::resultGetValue(std::move(create_result));
    
    // Decode
    auto decode_result = encoder.reconstruct(available_shards);
    ASSERT_TRUE(!ec_cpp::resultHasError(decode_result));
    
    auto recovered = ec_cpp::resultGetValue(std::move(decode_result));
    if (recovered.size() > test_data.size()) {
        recovered.resize(test_data.size());
    }
    
    // Verify
    ASSERT_EQ(recovered.size(), test_data.size());
    ASSERT_TRUE(recovered == test_data);
}

// =============== Gossip Mode Tests ===============

TEST(calculate_neighbours) {
    // Test: calculate neighbors for node
    // node_index=2, neighbours=2, node_count=8 -> {3, 4}
    auto neighbours = Config::calculate_neighbours(2, 2, 8);
    ASSERT_EQ(neighbours.size(), 2);
    ASSERT_EQ(neighbours[0], 3);
    ASSERT_EQ(neighbours[1], 4);
    
    // node_index=6, neighbours=3, node_count=8 -> {7, 0, 1}
    neighbours = Config::calculate_neighbours(6, 3, 8);
    ASSERT_EQ(neighbours.size(), 3);
    ASSERT_EQ(neighbours[0], 7);
    ASSERT_EQ(neighbours[1], 0);
    ASSERT_EQ(neighbours[2], 1);
    
    // node_index=7, neighbours=2, node_count=8 -> {0, 1}
    neighbours = Config::calculate_neighbours(7, 2, 8);
    ASSERT_EQ(neighbours.size(), 2);
    ASSERT_EQ(neighbours[0], 0);
    ASSERT_EQ(neighbours[1], 1);
    
    // node_index=0, neighbours=3, node_count=5 -> {1, 2, 3}
    neighbours = Config::calculate_neighbours(0, 3, 5);
    ASSERT_EQ(neighbours.size(), 3);
    ASSERT_EQ(neighbours[0], 1);
    ASSERT_EQ(neighbours[1], 2);
    ASSERT_EQ(neighbours[2], 3);
    
    // Edge case: neighbours >= node_count - 1
    neighbours = Config::calculate_neighbours(0, 10, 5);
    ASSERT_EQ(neighbours.size(), 4);  // Maximum node_count - 1 neighbors
    
    // Check that own node is not included in neighbors
    for (size_t node_idx : neighbours) {
        ASSERT_TRUE(node_idx != 0);  // Node 0 should not be in its own neighbors
    }
    
    // Check uniqueness of neighbors
    std::set<size_t> unique_neighbours(neighbours.begin(), neighbours.end());
    ASSERT_EQ(unique_neighbours.size(), neighbours.size());
}

TEST(is_neighbour) {
    // Test: check if node is a neighbor
    // For node 2 with 2 neighbors: 3 and 4 are neighbors, others are not
    ASSERT_TRUE(Config::is_neighbour(3, 2, 2, 8));
    ASSERT_TRUE(Config::is_neighbour(4, 2, 2, 8));
    ASSERT_TRUE(!Config::is_neighbour(5, 2, 2, 8));
    ASSERT_TRUE(!Config::is_neighbour(2, 2, 2, 8));  // Not neighbor to itself
    ASSERT_TRUE(!Config::is_neighbour(1, 2, 2, 8));
    
    // For node 7 with 2 neighbors: 0 and 1 are neighbors (wrap around)
    ASSERT_TRUE(Config::is_neighbour(0, 7, 2, 8));
    ASSERT_TRUE(Config::is_neighbour(1, 7, 2, 8));
    ASSERT_TRUE(!Config::is_neighbour(2, 7, 2, 8));
}

TEST(select_targets_from_neighbours) {
    // Test: select targets from neighbors
    std::vector<size_t> neighbours = {3, 4, 5, 6, 7};
    
    // Select 2 targets
    auto targets = Config::select_targets_for_slot(neighbours, 2, 100, 0);
    ASSERT_EQ(targets.size(), 2);
    
    // All targets must be from neighbors
    for (size_t target : targets) {
        bool found = std::find(neighbours.begin(), neighbours.end(), target) != neighbours.end();
        ASSERT_TRUE(found);
    }
    
    // Targets must be unique
    std::set<size_t> unique_targets(targets.begin(), targets.end());
    ASSERT_EQ(unique_targets.size(), targets.size());
}

TEST(select_targets_deterministic) {
    // Test: determinism of target selection
    // Same slot + node_index = same result
    std::vector<size_t> neighbours = {1, 2, 3, 4, 5};
    
    auto targets1 = Config::select_targets_for_slot(neighbours, 2, 42, 0);
    auto targets2 = Config::select_targets_for_slot(neighbours, 2, 42, 0);
    
    ASSERT_EQ(targets1.size(), targets2.size());
    for (size_t i = 0; i < targets1.size(); ++i) {
        ASSERT_EQ(targets1[i], targets2[i]);
    }
}

// =============== GossipData Serialization Tests ===============

TEST(gossip_data_serialization) {
    GossipData original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.original_size = 1000;
    original.data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    
    // Сериализация через NetworkMessageCodec
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message);
    
    // Проверяем тип сообщения
    auto msg_type = NetworkMessageCodec::get_message_type(serialized);
    ASSERT_TRUE(msg_type.has_value());
    ASSERT_TRUE(*msg_type == MessageType::Gossip);
    
    // Десериализация
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Проверяем что это GossipData
    ASSERT_TRUE(std::holds_alternative<GossipData>(*deserialized_msg));
    
    const GossipData& deserialized = std::get<GossipData>(*deserialized_msg);
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.original_size, original.original_size);
    ASSERT_TRUE(deserialized.data == original.data);
}

TEST(network_message_type_detection) {
    // Test: message type detection
    
    // Create GossipData
    GossipData gossip;
    gossip.slot = 1;
    gossip.source_node = 0;
    gossip.original_size = 10;
    gossip.data = {1, 2, 3};
    
    NetworkMessage gossip_msg = gossip;
    auto gossip_serialized = NetworkMessageCodec::serialize(gossip_msg);
    
    // GossipData should be detected as gossip
    ASSERT_TRUE(NetworkMessageCodec::is_gossip(gossip_serialized));
    ASSERT_TRUE(!NetworkMessageCodec::is_erasure_coded(gossip_serialized));
    
    // Create NetData
    NetData net_data;
    net_data.slot = 1;
    net_data.source_node = 0;
    net_data.shard_index = 0;
    net_data.total_shards = 10;
    net_data.recovery_threshold = 4;
    net_data.original_size = 10;
    net_data.shard_data = {1, 2, 3};
    
    NetworkMessage net_msg = net_data;
    auto net_serialized = NetworkMessageCodec::serialize(net_msg);
    
    // NetData should be detected as erasure coded
    ASSERT_TRUE(NetworkMessageCodec::is_erasure_coded(net_serialized));
    ASSERT_TRUE(!NetworkMessageCodec::is_gossip(net_serialized));
}

int main() {
    std::cout << "=== Running Unit Tests ===" << std::endl;
    
    // Config tests
    RUN_TEST(calculate_slot);
    RUN_TEST(calculate_generator_start);
    RUN_TEST(is_generator);
    RUN_TEST(calculate_target_node);
    
    // EC-CPP tests
    RUN_TEST(ec_cpp_basic);
    RUN_TEST(ec_cpp_recovery_threshold);
    
    // NetData tests
    RUN_TEST(netdata_serialization);
    
    // Routing tests
    RUN_TEST(routing_encode);
    
    // Integration test
    RUN_TEST(full_integration);
    
    // Gossip tests
    RUN_TEST(calculate_neighbours);
    RUN_TEST(is_neighbour);
    RUN_TEST(select_targets_from_neighbours);
    RUN_TEST(select_targets_deterministic);
    
    // Serialization tests
    RUN_TEST(gossip_data_serialization);
    RUN_TEST(network_message_type_detection);
    
    std::cout << "\n=== Test Summary ===" << std::endl;
    std::cout << "Total tests: " << total_tests << std::endl;
    std::cout << "Passed: " << (total_tests - failed_tests) << std::endl;
    std::cout << "Failed: " << failed_tests << std::endl;
    
    return failed_tests == 0 ? 0 : 1;
}
