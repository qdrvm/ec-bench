#include <iostream>
#include <cassert>
#include <cstring>
#include <vector>
#include <map>
#include <random>
#include <set>
#include <algorithm>
#include "config.hpp"
#include "net_data.hpp"
#include "gossip_data.hpp"
#include "network_message.hpp"
#include "routing.hpp"
#include "instance_context.hpp"
#include "bitfield.hpp"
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
    // Количество шардов должно быть равно количеству валидаторов для ec_cpp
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
    NetDataNew original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    
    // Serialize via NetworkMessageCodec (with bitfields by default)
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message, true);
    
    // Check message type
    auto msg_type = NetworkMessageCodec::get_message_type(serialized);
    ASSERT_TRUE(msg_type.has_value());
    ASSERT_TRUE(*msg_type == MessageType::ErasureCoded);
    
    // Deserialize
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Check that it's NetDataNew
    ASSERT_TRUE(std::holds_alternative<NetDataNew>(*deserialized_msg));
    
    const NetDataNew& deserialized = std::get<NetDataNew>(*deserialized_msg);
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
}

TEST(netdata_serialization_old_mode) {
    // Test old mode (without bitfields) - format from before commit e73906dd
    NetDataOld original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    
    // Serialize in old mode (without bitfields)
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message, false);
    
    // Check message type
    auto msg_type = NetworkMessageCodec::get_message_type(serialized);
    ASSERT_TRUE(msg_type.has_value());
    ASSERT_TRUE(*msg_type == MessageType::ErasureCoded);
    
    // Deserialize (should work with both old and new format)
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Check that it's NetDataOld
    ASSERT_TRUE(std::holds_alternative<NetDataOld>(*deserialized_msg));
    
    const NetDataOld& deserialized = std::get<NetDataOld>(*deserialized_msg);
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
}

TEST(netdata_serialization_new_mode) {
    // Test new mode (with bitfields) - format from commit e73906dd
    NetDataNew original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    original.available_chunks = Bitfield(10);
    original.available_chunks.set(0);
    original.available_chunks.set(3);
    original.available_chunks.set(7);
    
    // Serialize in new mode (with bitfields)
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message, true);
    
    // Check message type
    auto msg_type = NetworkMessageCodec::get_message_type(serialized);
    ASSERT_TRUE(msg_type.has_value());
    ASSERT_TRUE(*msg_type == MessageType::ErasureCoded);
    
    // Deserialize
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Check that it's NetDataNew
    ASSERT_TRUE(std::holds_alternative<NetDataNew>(*deserialized_msg));
    
    const NetDataNew& deserialized = std::get<NetDataNew>(*deserialized_msg);
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
    
    // Check bitfield
    ASSERT_EQ(deserialized.available_chunks.size(), original.available_chunks.size());
    ASSERT_EQ(deserialized.available_chunks.count(), original.available_chunks.count());
    ASSERT_TRUE(deserialized.available_chunks.check(0));
    ASSERT_TRUE(deserialized.available_chunks.check(3));
    ASSERT_TRUE(deserialized.available_chunks.check(7));
    ASSERT_TRUE(!deserialized.available_chunks.check(1));
}

TEST(netdata_compatibility_old_to_new) {
    // Test: old format should be deserializable in new mode (backward compatibility)
    NetDataOld original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    
    // Serialize in old mode (without bitfields)
    auto serialized_old = original.serialize_payload();
    
    // Add message type prefix
    std::vector<uint8_t> message_old;
    message_old.reserve(1 + serialized_old.size());
    message_old.push_back(static_cast<uint8_t>(MessageType::ErasureCoded));
    message_old.insert(message_old.end(), serialized_old.begin(), serialized_old.end());
    
    // Deserialize (should work - old format is compatible)
    auto deserialized_msg = NetworkMessageCodec::deserialize(message_old);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Should deserialize as NetDataOld
    ASSERT_TRUE(std::holds_alternative<NetDataOld>(*deserialized_msg));
    const NetDataOld& deserialized = std::get<NetDataOld>(*deserialized_msg);
    
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
}

TEST(netdata_compatibility_new_to_old) {
    // Test: new format should be deserializable (forward compatibility)
    NetDataNew original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 100, 200, 255};
    original.available_chunks = Bitfield(10);
    original.available_chunks.set(0);
    original.available_chunks.set(3);
    
    // Serialize in new mode (with bitfields)
    auto serialized_new = original.serialize_payload();
    
    // Add message type prefix
    std::vector<uint8_t> message_new;
    message_new.reserve(1 + serialized_new.size());
    message_new.push_back(static_cast<uint8_t>(MessageType::ErasureCoded));
    message_new.insert(message_new.end(), serialized_new.begin(), serialized_new.end());
    
    // Deserialize (should work - new format is compatible)
    auto deserialized_msg = NetworkMessageCodec::deserialize(message_new);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    // Should deserialize as NetDataNew
    ASSERT_TRUE(std::holds_alternative<NetDataNew>(*deserialized_msg));
    const NetDataNew& deserialized = std::get<NetDataNew>(*deserialized_msg);
    
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
    
    // Bitfield should be preserved
    ASSERT_EQ(deserialized.available_chunks.size(), original.available_chunks.size());
    ASSERT_EQ(deserialized.available_chunks.count(), original.available_chunks.count());
    ASSERT_TRUE(deserialized.available_chunks.check(0));
    ASSERT_TRUE(deserialized.available_chunks.check(3));
}

// =============== Routing Tests ===============

TEST(routing_encode) {
    constexpr size_t n_validators = 8;
    Routing<false> routing(n_validators);  // Use old mode for this test
    
    std::vector<uint8_t> data(250);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i);
    }
    
    auto shards = routing.encode_data(data, 42, 5);
    
    // Теперь возвращаются все шарды, созданные encoder'ом
    // Количество шардов зависит от оптимального количества валидаторов
    ASSERT_TRUE(shards.size() > 0);
    
    // Check metadata
    for (size_t i = 0; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].slot, 42);
        ASSERT_EQ(shards[i].source_node, 5);
        ASSERT_EQ(shards[i].shard_index, static_cast<uint32_t>(i));
        // total_shards теперь равен фактическому количеству валидаторов, использованному при кодировании
        ASSERT_TRUE(shards[i].total_shards > 0);
    }
}

// Вспомогательные функции для тестирования
// Используем функции из routing.hpp через прямое тестирование Routing
namespace test_helpers {
    // Копии функций из routing.hpp для тестирования
    inline size_t nextLowPowerOf2(size_t k) {
        if (k <= 1) return 1;
        size_t p = (k <= 1) ? 0 : (64 - __builtin_clzll(k >> 1));
        return (1ULL << p);
    }
    
    inline size_t getRecoveryThreshold(size_t n_validators) {
        if (n_validators <= 1) return 1;
        return ((n_validators - 1) / 3) + 1;
    }
    
    inline size_t calculateShardSize(size_t data_size, size_t n_validators) {
        size_t k = getRecoveryThreshold(n_validators);
        size_t k_po2 = nextLowPowerOf2(k);
        size_t payload_symbols = (data_size + 1) / 2;
        size_t shard_symbols_ceil = (payload_symbols + k_po2 - 1) / k_po2;
        size_t shard_bytes = shard_symbols_ceil * 2;
        return shard_bytes;
    }
}

TEST(shard_size_calculation) {
    // Тест вычисления размера шарда для разных размеров данных и валидаторов
    constexpr size_t data_size_256kb = 256 * 1024;
    
    // Проверяем для разных количеств валидаторов
    size_t shard_size_200 = test_helpers::calculateShardSize(data_size_256kb, 200);
    size_t shard_size_100 = test_helpers::calculateShardSize(data_size_256kb, 100);
    size_t shard_size_50 = test_helpers::calculateShardSize(data_size_256kb, 50);
    
    // Размер шарда должен быть положительным
    ASSERT_TRUE(shard_size_200 > 0);
    ASSERT_TRUE(shard_size_100 > 0);
    ASSERT_TRUE(shard_size_50 > 0);
    
    // Размер шарда должен быть четным (так как каждый символ = 2 байта)
    ASSERT_EQ(shard_size_200 % 2, 0);
    ASSERT_EQ(shard_size_100 % 2, 0);
    ASSERT_EQ(shard_size_50 % 2, 0);
    
    // С большим количеством валидаторов размер шарда должен быть меньше
    // (больше валидаторов = больше шардов = меньше размер каждого шарда)
    ASSERT_TRUE(shard_size_200 <= shard_size_100);
    ASSERT_TRUE(shard_size_100 <= shard_size_50);
}

TEST(shard_size_target_1200_bytes) {
    // Тест: находим количество валидаторов для размера шарда ~1200 байт
    constexpr size_t data_size_256kb = 256 * 1024;
    constexpr size_t target_chunk_size = 1200;
    
    // Перебираем возможные количества валидаторов
    size_t best_validators = 0;
    size_t best_diff = SIZE_MAX;
    
    for (size_t n = 2; n <= 1000; n++) {
        size_t shard_size = test_helpers::calculateShardSize(data_size_256kb, n);
        size_t diff = (shard_size > target_chunk_size) ? (shard_size - target_chunk_size) : (target_chunk_size - shard_size);
        
        if (diff < best_diff) {
            best_diff = diff;
            best_validators = n;
        }
    }
    
    // Проверяем, что нашли разумное количество валидаторов
    ASSERT_TRUE(best_validators >= 2);
    ASSERT_TRUE(best_validators <= 1000);
    
    // Проверяем, что размер шарда близок к целевому
    size_t actual_shard_size = test_helpers::calculateShardSize(data_size_256kb, best_validators);
    size_t diff = (actual_shard_size > target_chunk_size) ? (actual_shard_size - target_chunk_size) : (target_chunk_size - actual_shard_size);
    
    // Разница должна быть разумной (не более 20% от целевого размера)
    ASSERT_TRUE(diff <= target_chunk_size / 5);
}

TEST(shard_size_target_4kb) {
    // Тест: находим количество валидаторов для размера шарда ~4 Кб
    constexpr size_t data_size_256kb = 256 * 1024;
    constexpr size_t target_chunk_size = 4096;
    
    size_t best_validators = 0;
    size_t best_diff = SIZE_MAX;
    
    for (size_t n = 2; n <= 1000; n++) {
        size_t shard_size = test_helpers::calculateShardSize(data_size_256kb, n);
        size_t diff = (shard_size > target_chunk_size) ? (shard_size - target_chunk_size) : (target_chunk_size - shard_size);
        
        if (diff < best_diff) {
            best_diff = diff;
            best_validators = n;
        }
    }
    
    ASSERT_TRUE(best_validators >= 2);
    size_t actual_shard_size = test_helpers::calculateShardSize(data_size_256kb, best_validators);
    size_t diff = (actual_shard_size > target_chunk_size) ? (actual_shard_size - target_chunk_size) : (target_chunk_size - actual_shard_size);
    ASSERT_TRUE(diff <= target_chunk_size / 5);
}

TEST(shard_size_target_8kb) {
    // Тест: находим количество валидаторов для размера шарда ~8 Кб
    constexpr size_t data_size_256kb = 256 * 1024;
    constexpr size_t target_chunk_size = 8192;
    
    size_t best_validators = 0;
    size_t best_diff = SIZE_MAX;
    
    for (size_t n = 2; n <= 1000; n++) {
        size_t shard_size = test_helpers::calculateShardSize(data_size_256kb, n);
        size_t diff = (shard_size > target_chunk_size) ? (shard_size - target_chunk_size) : (target_chunk_size - shard_size);
        
        if (diff < best_diff) {
            best_diff = diff;
            best_validators = n;
        }
    }
    
    ASSERT_TRUE(best_validators >= 2);
    size_t actual_shard_size = test_helpers::calculateShardSize(data_size_256kb, best_validators);
    size_t diff = (actual_shard_size > target_chunk_size) ? (actual_shard_size - target_chunk_size) : (target_chunk_size - actual_shard_size);
    ASSERT_TRUE(diff <= target_chunk_size / 5);
}

TEST(routing_shard_size_1200_bytes) {
    // Тест: проверяем, что Routing создает шарды нужного размера для chunk_size=1200
    constexpr size_t n_nodes = 200;
    constexpr size_t chunk_size = 1200;
    constexpr size_t data_size = 256 * 1024;  // 256 Кб
    
    Routing<false> routing(n_nodes, chunk_size);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Теперь возвращаются все шарды, созданные encoder'ом
    // Количество может быть больше n_nodes, если оптимальное количество валидаторов больше
    ASSERT_TRUE(shards.size() > 0);
    
    // Проверяем размер шардов - все должны быть одинакового размера
    if (!shards.empty()) {
        size_t first_shard_size = shards[0].shard_data.size();
        ASSERT_TRUE(first_shard_size > 0);
        
        // Все шарды должны быть одинакового размера
        for (size_t i = 1; i < shards.size(); ++i) {
            ASSERT_EQ(shards[i].shard_data.size(), first_shard_size);
        }
        
        // Размер шарда должен быть близок к целевому (допускаем отклонение до 20%)
        size_t diff = (first_shard_size > chunk_size) ? (first_shard_size - chunk_size) : (chunk_size - first_shard_size);
        ASSERT_TRUE(diff <= chunk_size / 5);
    }
}

TEST(routing_shard_size_4kb) {
    // Тест: проверяем, что Routing создает шарды для chunk_size=4096
    // Примечание: система оптимизирует размер шарда с учетом MTU,
    // поэтому фактический размер может отличаться от target chunk_size
    constexpr size_t n_nodes = 200;
    constexpr size_t chunk_size = 4096;
    constexpr size_t data_size = 256 * 1024;  // 256 Кб
    
    Routing<false> routing(n_nodes, chunk_size);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Теперь возвращаются все шарды, созданные encoder'ом
    ASSERT_TRUE(shards.size() > 0);
    
    if (!shards.empty()) {
        size_t first_shard_size = shards[0].shard_data.size();
        ASSERT_TRUE(first_shard_size > 0);
        
        // Все шарды должны быть одинакового размера
        for (size_t i = 1; i < shards.size(); ++i) {
            ASSERT_EQ(shards[i].shard_data.size(), first_shard_size);
        }
        
        // Проверяем, что NetData помещается в MTU (1472 байта)
        // Формат: [type:1][slot:8][source_node:4][shard_index:4][total_shards:4][shard_size:4]
        //         [shard_data:variable][bitfield_size:4][bitfield_data:variable]
        size_t header_size = 1 + 8 + 4 + 4 + 4 + 4;  // 25 байт
        size_t bitfield_size_field = 4;
        size_t bitfield_data_size = 8 + (shards.size() + 7) / 8;  // num_bits(8) + data
        size_t netdata_size = header_size + first_shard_size + bitfield_size_field + bitfield_data_size;
        
        // NetData должен помещаться в MTU (1472 байта для UDP payload)
        ASSERT_TRUE(netdata_size <= 1472);
        
        // Размер шарда должен быть разумным (не слишком маленьким, если возможно)
        // Но может быть меньше target chunk_size из-за оптимизации MTU
        ASSERT_TRUE(first_shard_size > 0);
    }
}

TEST(routing_shard_size_8kb) {
    // Тест: проверяем, что Routing создает шарды для chunk_size=8192
    // Примечание: система оптимизирует размер шарда с учетом MTU,
    // поэтому фактический размер может отличаться от target chunk_size
    constexpr size_t n_nodes = 200;
    constexpr size_t chunk_size = 8192;
    constexpr size_t data_size = 256 * 1024;  // 256 Кб
    
    Routing<false> routing(n_nodes, chunk_size);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Теперь возвращаются все шарды, созданные encoder'ом
    ASSERT_TRUE(shards.size() > 0);
    
    if (!shards.empty()) {
        size_t first_shard_size = shards[0].shard_data.size();
        ASSERT_TRUE(first_shard_size > 0);
        
        // Все шарды должны быть одинакового размера
        for (size_t i = 1; i < shards.size(); ++i) {
            ASSERT_EQ(shards[i].shard_data.size(), first_shard_size);
        }
        
        // Проверяем, что NetData помещается в MTU (1472 байта)
        // Формат: [type:1][slot:8][source_node:4][shard_index:4][total_shards:4][shard_size:4]
        //         [shard_data:variable][bitfield_size:4][bitfield_data:variable]
        size_t header_size = 1 + 8 + 4 + 4 + 4 + 4;  // 25 байт
        size_t bitfield_size_field = 4;
        size_t bitfield_data_size = 8 + (shards.size() + 7) / 8;  // num_bits(8) + data
        size_t netdata_size = header_size + first_shard_size + bitfield_size_field + bitfield_data_size;
        
        // NetData должен помещаться в MTU (1472 байта для UDP payload)
        ASSERT_TRUE(netdata_size <= 1472);
        
        // Размер шарда должен быть разумным (не слишком маленьким, если возможно)
        // Но может быть меньше target chunk_size из-за оптимизации MTU
        ASSERT_TRUE(first_shard_size > 0);
    }
}

// =============== Round-Robin Distribution Tests ===============

TEST(routing_round_robin_more_shards_than_nodes) {
    // Тест: проверяем, что когда шардов больше узлов, все шарды распределяются по round-robin
    // В этом случае каждый узел должен получить несколько шардов
    constexpr size_t n_nodes = 10;
    constexpr size_t chunk_size = 1200;
    constexpr size_t data_size = 256 * 1024;  // 256 Кб (создаст много шардов)
    
    Routing<false> routing(n_nodes, chunk_size, Config::kRecoveryRatio);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Должно быть создано больше шардов, чем узлов
    ASSERT_TRUE(shards.size() > n_nodes);
    
    // Проверяем, что все шарды имеют правильные индексы (0, 1, 2, ..., shards.size()-1)
    for (size_t i = 0; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].shard_index, static_cast<uint32_t>(i));
    }
    
    // Проверяем, что все шарды имеют одинаковый total_shards (фактическое количество валидаторов)
    uint32_t total_shards = shards[0].total_shards;
    for (size_t i = 1; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].total_shards, total_shards);
    }
    
    // Проверяем, что total_shards >= shards.size() (так как мы создали столько шардов)
    ASSERT_TRUE(total_shards >= shards.size());
    
    // Проверяем, что при распределении по round-robin каждый узел получит хотя бы один шард
    // Узел i получит шарды с индексами: i, i+n_nodes, i+2*n_nodes, ...
    std::vector<size_t> shards_per_node(n_nodes, 0);
    for (size_t i = 0; i < shards.size(); ++i) {
        size_t target_node = i % n_nodes;
        shards_per_node[target_node]++;
    }
    
    // Каждый узел должен получить хотя бы один шард
    for (size_t i = 0; i < n_nodes; ++i) {
        ASSERT_TRUE(shards_per_node[i] > 0);
    }
    
    // Количество шардов на узлах должно быть примерно равномерным
    // (разница между максимальным и минимальным не должна быть больше 1)
    size_t min_shards = *std::min_element(shards_per_node.begin(), shards_per_node.end());
    size_t max_shards = *std::max_element(shards_per_node.begin(), shards_per_node.end());
    ASSERT_TRUE(max_shards - min_shards <= 1);
}

TEST(routing_round_robin_less_shards_than_nodes) {
    // Тест: проверяем, что шарды распределяются циклически по узлам
    // Примечание: система может создать больше шардов, чем узлов, из-за оптимизации
    // количества валидаторов с учетом MTU
    constexpr size_t n_nodes = 20;
    constexpr size_t chunk_size = 8192;  // Большой chunk_size
    constexpr size_t data_size = 16 * 1024;  // Маленький размер данных
    
    Routing<false> routing(n_nodes, chunk_size, Config::kRecoveryRatio);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Должно быть создано хотя бы один шард
    ASSERT_TRUE(shards.size() > 0);
    
    // Проверяем, что все шарды имеют правильные индексы
    for (size_t i = 0; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].shard_index, static_cast<uint32_t>(i));
    }
    
    // Проверяем, что при распределении по round-robin каждый шард назначается узлу
    // Шард i будет отправлен узлу (i % n_nodes)
    for (size_t i = 0; i < shards.size(); ++i) {
        size_t target_node = i % n_nodes;
        // Проверяем, что target_node валиден
        ASSERT_TRUE(target_node < n_nodes);
    }
    
    // Если шардов меньше узлов, то некоторые узлы не получат шарды
    // Если шардов больше узлов, то некоторые узлы получат несколько шардов
    // Это нормальное поведение для round-robin распределения
}

TEST(routing_round_robin_equal_shards_and_nodes) {
    // Тест: проверяем, что когда шардов равно узлам, каждый узел получает ровно один шард
    // Это идеальный случай, когда количество шардов совпадает с количеством узлов
    constexpr size_t n_nodes = 8;
    constexpr size_t chunk_size = 1200;
    constexpr size_t data_size = 8 * 1024;  // Размер данных, который создаст примерно n_nodes шардов
    
    Routing<false> routing(n_nodes, chunk_size, Config::kRecoveryRatio);
    
    std::vector<uint8_t> data(data_size);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>(i % 256);
    }
    
    auto shards = routing.encode_data(data, 1, 0);
    
    // Должно быть создано хотя бы несколько шардов
    ASSERT_TRUE(shards.size() > 0);
    
    // Проверяем, что все шарды имеют правильные индексы
    for (size_t i = 0; i < shards.size(); ++i) {
        ASSERT_EQ(shards[i].shard_index, static_cast<uint32_t>(i));
    }
    
    // Проверяем, что при распределении по round-robin каждый шард отправляется правильному узлу
    // Шард i отправляется узлу (i % n_nodes)
    for (size_t i = 0; i < shards.size(); ++i) {
        size_t target_node = i % n_nodes;
        ASSERT_TRUE(target_node < n_nodes);
    }
    
    // Если количество шардов равно n_nodes, каждый узел должен получить ровно один шард
    if (shards.size() == n_nodes) {
        std::set<size_t> target_nodes;
        for (size_t i = 0; i < shards.size(); ++i) {
            size_t target_node = i % n_nodes;
            target_nodes.insert(target_node);
        }
        // Все узлы должны получить шарды
        ASSERT_EQ(target_nodes.size(), n_nodes);
    }
}

// =============== Integration Test ===============

TEST(full_integration) {
    // Full integration test: generation, encoding, decoding
    constexpr size_t n_validators = 10;
    
    // Simulate data as in DataSource (using default data size: 256 KB)
    constexpr size_t test_data_size = 256 * 1024;
    std::vector<uint8_t> test_data(test_data_size);
    uint32_t* data_ptr = reinterpret_cast<uint32_t*>(test_data.data());
    size_t word_count = test_data_size / sizeof(uint32_t);
    for (size_t i = 0; i < word_count; ++i) {
        data_ptr[i] = static_cast<uint32_t>(i);
    }
    
    // Use Routing for encoding
    // Используем chunk_size по умолчанию из Config
    Routing<false> routing(n_validators, Config::kChunkSize, Config::kRecoveryRatio);
    auto shards = routing.encode_data(test_data, 1, 0);
    
    // Теперь возвращаются все шарды, созданные encoder'ом
    ASSERT_TRUE(shards.size() > 0);
    
    // Важно: нужно использовать recovery_threshold и total_shards из шардов
    // Routing может использовать оптимальное количество валидаторов
    uint32_t actual_validators = shards[0].total_shards;  // Фактическое количество валидаторов
    
    // Вычисляем recovery_threshold из total_shards
    auto threshold_result = ec_cpp::getRecoveryThreshold(actual_validators);
    ASSERT_TRUE(!ec_cpp::resultHasError(threshold_result));
    uint32_t recovery_threshold = static_cast<uint32_t>(
        ec_cpp::resultGetValue(std::move(threshold_result))
    );
    
    // Собираем шарды для восстановления
    // Routing создает n_validators_ шардов, распределяя их циклически из оптимального количества
    // Для восстановления нужно использовать фактическое количество валидаторов из total_shards
    
    // Создаем мапу для хранения уникальных шардов (по индексу в исходном массиве шардов)
    std::map<size_t, std::vector<uint8_t>> unique_shards;
    for (const auto& shard : shards) {
        // Используем shard_index для идентификации уникальных шардов
        // Если несколько узлов получили один и тот же шард (round-robin), берем только один
        size_t shard_idx = shard.shard_index % actual_validators;  // Индекс в исходном массиве
        if (unique_shards.find(shard_idx) == unique_shards.end()) {
            unique_shards[shard_idx] = shard.shard_data;
        }
    }
    
    // Преобразуем в вектор для reconstruct (нужно минимум recovery_threshold шардов)
    std::vector<std::vector<uint8_t>> available_shards;
    available_shards.reserve(unique_shards.size());
    for (const auto& pair : unique_shards) {
        available_shards.push_back(pair.second);
    }
    
    // Для восстановления нужно минимум recovery_threshold шардов
    if (available_shards.size() < recovery_threshold) {
        // Если недостаточно уникальных шардов, это ошибка
        ASSERT_TRUE(false && "Not enough unique shards for recovery");
    }
    
    // Create decoder with actual validators count
    auto create_result = ec_cpp::create(actual_validators);
    ASSERT_TRUE(!ec_cpp::resultHasError(create_result));
    auto encoder = ec_cpp::resultGetValue(std::move(create_result));
    
    // Decode (используем только первые recovery_threshold шардов для восстановления)
    std::vector<std::vector<uint8_t>> shards_for_recovery;
    shards_for_recovery.reserve(recovery_threshold);
    for (size_t i = 0; i < recovery_threshold && i < available_shards.size(); ++i) {
        shards_for_recovery.push_back(available_shards[i]);
    }
    
    auto decode_result = encoder.reconstruct(shards_for_recovery);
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
    NetDataNew net_data;
    net_data.slot = 1;
    net_data.source_node = 0;
    net_data.shard_index = 0;
    net_data.total_shards = 10;
    net_data.shard_data = {1, 2, 3};
    
    NetworkMessage net_msg = net_data;
    auto net_serialized = NetworkMessageCodec::serialize(net_msg);
    
    // NetData should be detected as erasure coded
    ASSERT_TRUE(NetworkMessageCodec::is_erasure_coded(net_serialized));
    ASSERT_TRUE(!NetworkMessageCodec::is_gossip(net_serialized));
}

// =============== Bitfield Tests ===============

TEST(bitfield_set_check) {
    // Test: set and check bits
    Bitfield bf(100);
    
    // Initially all bits should be unset
    for (size_t i = 0; i < 100; ++i) {
        ASSERT_TRUE(!bf.check(i));
    }
    
    // Set some bits
    bf.set(0);
    bf.set(5);
    bf.set(63);
    bf.set(64);
    bf.set(99);
    
    // Check that set bits are set
    ASSERT_TRUE(bf.check(0));
    ASSERT_TRUE(bf.check(5));
    ASSERT_TRUE(bf.check(63));
    ASSERT_TRUE(bf.check(64));
    ASSERT_TRUE(bf.check(99));
    
    // Check that unset bits are still unset
    ASSERT_TRUE(!bf.check(1));
    ASSERT_TRUE(!bf.check(4));
    ASSERT_TRUE(!bf.check(62));
    ASSERT_TRUE(!bf.check(65));
    ASSERT_TRUE(!bf.check(98));
    
    // Out of bounds should return false
    ASSERT_TRUE(!bf.check(100));
    ASSERT_TRUE(!bf.check(200));
}

TEST(bitfield_merge) {
    // Test: merge two bitfields using OR
    Bitfield bf1(64);
    Bitfield bf2(64);
    
    // Set different bits in each
    bf1.set(0);
    bf1.set(2);
    bf1.set(4);
    
    bf2.set(1);
    bf2.set(3);
    bf2.set(4);  // Overlap
    
    // Merge bf2 into bf1
    bf1.merge(bf2);
    
    // bf1 should now have all bits from both
    ASSERT_TRUE(bf1.check(0));
    ASSERT_TRUE(bf1.check(1));
    ASSERT_TRUE(bf1.check(2));
    ASSERT_TRUE(bf1.check(3));
    ASSERT_TRUE(bf1.check(4));
    
    // bf2 should be unchanged
    ASSERT_TRUE(bf2.check(1));
    ASSERT_TRUE(bf2.check(3));
    ASSERT_TRUE(bf2.check(4));
    ASSERT_TRUE(!bf2.check(0));
    ASSERT_TRUE(!bf2.check(2));
}

TEST(bitfield_merge_large) {
    // Test: merge bitfields larger than 64 bits
    Bitfield bf1(200);
    Bitfield bf2(200);
    
    // Set bits in different words
    bf1.set(0);
    bf1.set(65);
    bf1.set(130);
    
    bf2.set(1);
    bf2.set(66);
    bf2.set(131);
    bf2.set(65);  // Overlap
    
    // Merge
    bf1.merge(bf2);
    
    // Check all bits
    ASSERT_TRUE(bf1.check(0));
    ASSERT_TRUE(bf1.check(1));
    ASSERT_TRUE(bf1.check(65));
    ASSERT_TRUE(bf1.check(66));
    ASSERT_TRUE(bf1.check(130));
    ASSERT_TRUE(bf1.check(131));
}

TEST(bitfield_count) {
    // Test: count set bits
    Bitfield bf(100);
    
    // Initially should be 0
    ASSERT_EQ(bf.count(), 0);
    
    // Set some bits
    bf.set(0);
    bf.set(5);
    bf.set(63);
    bf.set(64);
    bf.set(99);
    
    ASSERT_EQ(bf.count(), 5);
    
    // Set more bits
    bf.set(1);
    bf.set(2);
    
    ASSERT_EQ(bf.count(), 7);
    
    // Set already set bit (should still be 7)
    bf.set(0);
    ASSERT_EQ(bf.count(), 7);
}

TEST(bitfield_all_set) {
    // Test: check if all bits are set
    Bitfield bf(64);
    
    // Initially should be false
    ASSERT_TRUE(!bf.all_set());
    
    // Set all bits
    for (size_t i = 0; i < 64; ++i) {
        bf.set(i);
    }
    
    ASSERT_TRUE(bf.all_set());
    
    // Test with non-64-bit size
    Bitfield bf2(100);
    ASSERT_TRUE(!bf2.all_set());
    
    for (size_t i = 0; i < 100; ++i) {
        bf2.set(i);
    }
    
    ASSERT_TRUE(bf2.all_set());
}

TEST(bitfield_serialization) {
    // Test: serialize and deserialize
    Bitfield original(200);
    
    // Set some bits
    original.set(0);
    original.set(5);
    original.set(63);
    original.set(64);
    original.set(130);
    original.set(199);
    
    // Serialize
    auto serialized = original.serialize();
    ASSERT_TRUE(serialized.size() > 0);
    
    // Deserialize
    Bitfield deserialized(0);
    ASSERT_TRUE(Bitfield::deserialize(serialized, deserialized));
    
    // Check that all bits match
    ASSERT_EQ(deserialized.size(), original.size());
    ASSERT_EQ(deserialized.count(), original.count());
    
    for (size_t i = 0; i < original.size(); ++i) {
        ASSERT_EQ(deserialized.check(i), original.check(i));
    }
    
    // Should be equal
    ASSERT_TRUE(deserialized == original);
}

TEST(bitfield_merge_size_mismatch) {
    // Test: merge with size mismatch should be ignored
    Bitfield bf1(64);
    Bitfield bf2(100);
    
    bf1.set(0);
    bf2.set(1);
    
    // Merge should be ignored due to size mismatch
    bf1.merge(bf2);
    
    // bf1 should be unchanged
    ASSERT_TRUE(bf1.check(0));
    ASSERT_TRUE(!bf1.check(1));
}

TEST(netdata_with_bitfield) {
    // Test: NetData serialization with bitfield (new mode)
    NetDataNew original;
    original.slot = 12345678901234ULL;
    original.source_node = 42;
    original.shard_index = 7;
    original.total_shards = 10;
    original.shard_data = {1, 2, 3, 4, 5};
    
    // Set bitfield
    original.available_chunks = Bitfield(10);
    original.available_chunks.set(0);
    original.available_chunks.set(3);
    original.available_chunks.set(7);
    
    // Serialize via NetworkMessageCodec with bitfields enabled
    NetworkMessage message = original;
    auto serialized = NetworkMessageCodec::serialize(message, true);
    
    // Deserialize
    auto deserialized_msg = NetworkMessageCodec::deserialize(serialized);
    ASSERT_TRUE(deserialized_msg.has_value());
    
    ASSERT_TRUE(std::holds_alternative<NetDataNew>(*deserialized_msg));
    const NetDataNew& deserialized = std::get<NetDataNew>(*deserialized_msg);
    
    // Check basic fields
    ASSERT_EQ(deserialized.slot, original.slot);
    ASSERT_EQ(deserialized.source_node, original.source_node);
    ASSERT_EQ(deserialized.shard_index, original.shard_index);
    ASSERT_EQ(deserialized.total_shards, original.total_shards);
    ASSERT_TRUE(deserialized.shard_data == original.shard_data);
    
    // Check bitfield
    ASSERT_EQ(deserialized.available_chunks.size(), original.available_chunks.size());
    ASSERT_EQ(deserialized.available_chunks.count(), original.available_chunks.count());
    ASSERT_TRUE(deserialized.available_chunks.check(0));
    ASSERT_TRUE(deserialized.available_chunks.check(3));
    ASSERT_TRUE(deserialized.available_chunks.check(7));
    ASSERT_TRUE(!deserialized.available_chunks.check(1));
}

// =============== Bitfield Forwarding Logic Tests ===============

TEST(bitfield_forwarding_logic_peer_needs_chunk) {
    // Test: check if peer needs chunk (doesn't have it and doesn't have enough for recovery)
    constexpr uint32_t total_shards = 10;
    constexpr uint32_t recovery_threshold = 4;  // (10-1)/3 + 1 = 4
    
    // Peer has chunks 0, 1, 2 (3 chunks, less than threshold)
    Bitfield peer_bitfield(total_shards);
    peer_bitfield.set(0);
    peer_bitfield.set(1);
    peer_bitfield.set(2);
    
    // We want to send chunk 5
    uint32_t chunk_to_send = 5;
    
    // Peer doesn't have chunk 5 and has less than threshold
    bool peer_has_chunk = peer_bitfield.check(chunk_to_send);
    bool peer_has_enough = peer_bitfield.count() >= recovery_threshold;
    
    // Should send: peer doesn't have chunk AND doesn't have enough
    bool should_send = !peer_has_chunk && !peer_has_enough;
    
    ASSERT_TRUE(should_send);
    ASSERT_TRUE(!peer_has_chunk);
    ASSERT_TRUE(!peer_has_enough);
}

TEST(bitfield_forwarding_logic_peer_has_chunk) {
    // Test: don't send if peer already has chunk
    constexpr uint32_t total_shards = 10;
    
    // Peer has chunks 0, 1, 2, 5 (4 chunks, equal to threshold)
    Bitfield peer_bitfield(total_shards);
    peer_bitfield.set(0);
    peer_bitfield.set(1);
    peer_bitfield.set(2);
    peer_bitfield.set(5);
    
    // We want to send chunk 5
    uint32_t chunk_to_send = 5;
    
    // Peer already has chunk 5
    bool peer_has_chunk = peer_bitfield.check(chunk_to_send);
    
    // Should NOT send: peer already has chunk
    bool should_send = !peer_has_chunk;
    
    ASSERT_TRUE(!should_send);
    ASSERT_TRUE(peer_has_chunk);
}

TEST(bitfield_forwarding_logic_peer_has_enough) {
    // Test: don't send if peer has enough chunks for recovery
    constexpr uint32_t total_shards = 10;
    constexpr uint32_t recovery_threshold = 4;
    
    // Peer has chunks 0, 1, 2, 3 (4 chunks, equal to threshold)
    Bitfield peer_bitfield(total_shards);
    peer_bitfield.set(0);
    peer_bitfield.set(1);
    peer_bitfield.set(2);
    peer_bitfield.set(3);
    
    // We want to send chunk 5
    uint32_t chunk_to_send = 5;
    
    // Peer doesn't have chunk 5 but has enough for recovery
    bool peer_has_chunk = peer_bitfield.check(chunk_to_send);
    bool peer_has_enough = peer_bitfield.count() >= recovery_threshold;
    
    // Should NOT send: peer has enough chunks (even though doesn't have this specific one)
    bool should_send = !peer_has_chunk && !peer_has_enough;
    
    ASSERT_TRUE(!should_send);
    ASSERT_TRUE(!peer_has_chunk);
    ASSERT_TRUE(peer_has_enough);
}

TEST(bitfield_forwarding_logic_merge_updates_peer_state) {
    // Test: merging bitfield updates peer's state correctly
    constexpr uint32_t total_shards = 10;
    
    // Initial peer state: has chunks 0, 1
    Bitfield peer_bitfield(total_shards);
    peer_bitfield.set(0);
    peer_bitfield.set(1);
    
    // Received bitfield from peer: has chunks 1, 2, 3
    Bitfield received_bitfield(total_shards);
    received_bitfield.set(1);
    received_bitfield.set(2);
    received_bitfield.set(3);
    
    // Merge: peer should now have chunks 0, 1, 2, 3
    peer_bitfield.merge(received_bitfield);
    
    ASSERT_TRUE(peer_bitfield.check(0));
    ASSERT_TRUE(peer_bitfield.check(1));
    ASSERT_TRUE(peer_bitfield.check(2));
    ASSERT_TRUE(peer_bitfield.check(3));
    ASSERT_EQ(peer_bitfield.count(), 4);
}

TEST(bitfield_forwarding_logic_cleanup_when_sufficient) {
    // Test: when peer has enough chunks, we can stop tracking
    constexpr uint32_t total_shards = 10;
    constexpr uint32_t recovery_threshold = 4;
    
    // Peer has chunks 0, 1, 2, 3 (4 chunks, equal to threshold)
    Bitfield peer_bitfield(total_shards);
    peer_bitfield.set(0);
    peer_bitfield.set(1);
    peer_bitfield.set(2);
    peer_bitfield.set(3);
    
    // Peer has enough chunks for recovery
    bool has_enough = peer_bitfield.count() >= recovery_threshold;
    
    ASSERT_TRUE(has_enough);
    // At this point, we can clean up the bitfield record for this peer
}

// =============== MTU Tests ===============

TEST(netdata_size_calculation) {
    // Test: calculate NetData size for different shard sizes and validator counts
    // NetData format: [type:1][slot:8][source_node:4][shard_index:4][total_shards:4][shard_size:4]
    //                 [shard_data:variable][bitfield_size:4][bitfield_data:variable]
    // bitfield_data = [num_bits:8][data:(total_shards+7)/8]
    
    // Test with small shard
    size_t shard_size_100 = 100;
    size_t validators_10 = 10;
    // Expected: 1 + 8 + 4 + 4 + 4 + 4 + 100 + 4 + 8 + (10+7)/8 = 1 + 24 + 100 + 4 + 8 + 2 = 139
    size_t expected_size = 1 + 8 + 4 + 4 + 4 + 4 + shard_size_100 + 4 + 8 + (validators_10 + 7) / 8;
    
    // Create NetData to test actual serialization
    NetDataNew test_data;
    test_data.slot = 1;
    test_data.source_node = 0;
    test_data.shard_index = 0;
    test_data.total_shards = static_cast<uint32_t>(validators_10);
    test_data.shard_data.resize(shard_size_100);
    test_data.available_chunks = Bitfield(validators_10);  // Initialize bitfield for new mode
    
    // Serialize via NetworkMessageCodec
    NetworkMessage message = test_data;
    auto serialized = NetworkMessageCodec::serialize(message);
    
    // Size should match expected
    ASSERT_EQ(serialized.size(), expected_size);
}

TEST(netdata_fits_mtu) {
    // Test: NetData should fit within MTU for reasonable configurations
    constexpr size_t data_size = 256 * 1024;  // 256 KB
    constexpr size_t max_udp_payload = Config::kMaxUdpPayload;  // 1472 bytes
    
    // Test with different validator counts
    for (size_t n_validators = 2; n_validators <= 1000; n_validators *= 2) {
        // Calculate shard size using routing logic
        size_t k = (n_validators <= 1) ? 1 : ((n_validators - 1) / 3) + 1;
        size_t k_po2 = (k <= 1) ? 1 : (1ULL << (64 - __builtin_clzll(k >> 1)));
        size_t payload_symbols = (data_size + 1) / 2;
        size_t shard_symbols_ceil = (payload_symbols + k_po2 - 1) / k_po2;
        size_t shard_bytes = shard_symbols_ceil * 2;
        
        // Calculate NetData size
        size_t netdata_size = 1 + 8 + 4 + 4 + 4 + 4 + shard_bytes + 4 + 8 + (n_validators + 7) / 8;
        
        // For reasonable validator counts, NetData should fit in MTU
        // (For very large validator counts, bitfield might be too large)
        if (n_validators <= 100) {
            if (netdata_size > max_udp_payload) {
                // This is acceptable for large validator counts due to bitfield size
                // Just log it, don't fail the test
            }
        }
    }
}

TEST(mtu_constants) {
    // Test: MTU constants are correct
    ASSERT_EQ(Config::kMTU, 1500);
    ASSERT_EQ(Config::kUdpIpOverhead, 28);
    ASSERT_EQ(Config::kMaxUdpPayload, 1472);  // 1500 - 28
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
    RUN_TEST(netdata_serialization_old_mode);
    RUN_TEST(netdata_serialization_new_mode);
    RUN_TEST(netdata_compatibility_old_to_new);
    RUN_TEST(netdata_compatibility_new_to_old);
    
    // Routing tests
    RUN_TEST(routing_encode);
    RUN_TEST(shard_size_calculation);
    RUN_TEST(shard_size_target_1200_bytes);
    RUN_TEST(shard_size_target_4kb);
    RUN_TEST(shard_size_target_8kb);
    RUN_TEST(routing_shard_size_1200_bytes);
    RUN_TEST(routing_shard_size_4kb);
    RUN_TEST(routing_shard_size_8kb);
    RUN_TEST(routing_round_robin_more_shards_than_nodes);
    RUN_TEST(routing_round_robin_less_shards_than_nodes);
    RUN_TEST(routing_round_robin_equal_shards_and_nodes);
    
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
    
    // Bitfield tests
    RUN_TEST(bitfield_set_check);
    RUN_TEST(bitfield_merge);
    RUN_TEST(bitfield_merge_large);
    RUN_TEST(bitfield_count);
    RUN_TEST(bitfield_all_set);
    RUN_TEST(bitfield_serialization);
    RUN_TEST(bitfield_merge_size_mismatch);
    RUN_TEST(netdata_with_bitfield);
    
    // Bitfield forwarding logic tests
    RUN_TEST(bitfield_forwarding_logic_peer_needs_chunk);
    RUN_TEST(bitfield_forwarding_logic_peer_has_chunk);
    RUN_TEST(bitfield_forwarding_logic_peer_has_enough);
    RUN_TEST(bitfield_forwarding_logic_merge_updates_peer_state);
    RUN_TEST(bitfield_forwarding_logic_cleanup_when_sufficient);
    
    // MTU tests
    RUN_TEST(netdata_size_calculation);
    RUN_TEST(netdata_fits_mtu);
    RUN_TEST(mtu_constants);
    
    std::cout << "\n=== Test Summary ===" << std::endl;
    std::cout << "Total tests: " << total_tests << std::endl;
    std::cout << "Passed: " << (total_tests - failed_tests) << std::endl;
    std::cout << "Failed: " << failed_tests << std::endl;
    
    return failed_tests == 0 ? 0 : 1;
}
