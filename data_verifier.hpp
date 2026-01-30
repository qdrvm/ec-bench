#pragma once

#include "idata_verifier.hpp"
#include "config.hpp"
#include "logger.hpp"
#include <ec-cpp/ec-cpp.hpp>
#include <map>
#include <set>
#include <mutex>
#include <atomic>

template<bool UseBitfields>
class DataVerifier : public IDataVerifier<UseBitfields> {
public:
    DataVerifier(size_t node_index, size_t n_validators, size_t data_size) 
        : node_index_(node_index)
        , n_validators_(n_validators)
        , data_size_(data_size) {
    }
    
    ~DataVerifier() = default;
    
    bool add_chunk(const NetData<UseBitfields>& shard) override {
        std::lock_guard<std::mutex> lock(mutex_);
        
        stats_.chunks_received++;
        
        // Create key for grouping shards: (slot, source_node)
        MessageKey key{shard.slot, shard.source_node};

        // Cleanup old recovered message keys to prevent unbounded growth
        cleanup_old_recovered_messages(shard.slot);
        
        // Check if this message was already recovered - ignore duplicate chunks
        if (recovered_messages_.count(key) > 0) {
            // Already recovered, ignore this chunk to prevent memory leak
            return false;
        }
        
        // Get or create record for this message
        auto& msg = pending_messages_[key];
        
        // Initialize if this is first shard
        if (msg.shards.empty()) {
            msg.shards.resize(shard.total_shards);
            msg.total_shards = shard.total_shards;
            // Вычисляем recovery_threshold из total_shards
            auto threshold_result = ec_cpp::getRecoveryThreshold(shard.total_shards);
            if (!ec_cpp::resultHasError(threshold_result)) {
                msg.recovery_threshold = static_cast<uint32_t>(
                    ec_cpp::resultGetValue(std::move(threshold_result))
                );
            } else {
                // Fallback: используем формулу из routing.hpp
                if (shard.total_shards <= 1) {
                    msg.recovery_threshold = 1;
                } else {
                    msg.recovery_threshold = static_cast<uint32_t>(((shard.total_shards - 1) / 3) + 1);
                }
            }
            // Используем размер данных из контекста
            msg.original_size = static_cast<uint32_t>(data_size_);
        }
        
        // Add shard if not yet received
        if (shard.shard_index < msg.shards.size() && msg.shards[shard.shard_index].empty()) {
            msg.shards[shard.shard_index] = shard.shard_data;
            msg.received_count++;
            
            Logger::log("Node ", node_index_, ": Received shard ", shard.shard_index, 
                       "/", shard.total_shards, " for slot ", shard.slot, 
                       " from node ", shard.source_node,
                       " (", msg.received_count, "/", msg.recovery_threshold, " needed)");
        }
        
        // Try to recover if enough shards
        if (msg.received_count >= msg.recovery_threshold && !msg.recovered) {
            bool success = try_recover(key, msg);
            
            // Mark as recovered to prevent re-adding when new chunks arrive
            recovered_messages_.insert(key);
            
            // Clean up pending message
            pending_messages_.erase(key);
            
            return success;
        }
        
        return false;
    }
    
    VerifierStats get_stats() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        VerifierStats result = stats_;
        result.messages_pending = pending_messages_.size();
        return result;
    }
    
    void reset_stats() override {
        std::lock_guard<std::mutex> lock(mutex_);
        stats_ = VerifierStats{};
    }
    
    void log_stats() const override {
        auto stats = get_stats();
        Logger::log("=== Node ", node_index_, " Statistics ===");
        Logger::log("  Shards received: ", stats.chunks_received);
        Logger::log("  Messages recovered OK: ", stats.messages_recovered_ok);
        Logger::log("  Messages recovered with errors: ", stats.messages_recovered_err);
        Logger::log("  Messages pending: ", stats.messages_pending);
        Logger::log("================================");
    }
    
private:
    struct MessageKey {
        uint64_t slot;
        uint32_t source_node;
        
        bool operator<(const MessageKey& other) const {
            if (slot != other.slot) return slot < other.slot;
            return source_node < other.source_node;
        }
    };

    // Prevent unbounded growth of recovered_messages_.
    // We only need a recent window to ignore late duplicates/retransmits.
    void cleanup_old_recovered_messages(uint64_t current_slot) {
        // Keep last 10 slots (same retention window as in Instance bitfields/gossip state)
        constexpr uint64_t kKeepSlots = 10;
        for (auto it = recovered_messages_.begin(); it != recovered_messages_.end(); ) {
            if (it->slot + kKeepSlots < current_slot) {
                it = recovered_messages_.erase(it);
            } else {
                ++it;
            }
        }
    }
    
    struct PendingMessage {
        std::vector<std::vector<uint8_t>> shards;  // Index = shard_index, empty vector = not received
        uint32_t total_shards = 0;
        uint32_t recovery_threshold = 0;
        uint32_t original_size = 0;
        size_t received_count = 0;
        bool recovered = false;
    };
    
    bool try_recover(const MessageKey& key, PendingMessage& msg) {
        Logger::log("Node ", node_index_, ": Attempting recovery for slot ", key.slot, 
                   " from node ", key.source_node);
        
        // Create encoder for decoding
        // Важно: используем msg.total_shards (фактическое количество валидаторов, использованное при кодировании),
        // а не n_validators_ (количество узлов в сети), так как после наших изменений
        // оптимальное количество валидаторов может отличаться от количества узлов
        auto create_result = ec_cpp::create(msg.total_shards);
        if (ec_cpp::resultHasError(create_result)) {
            Logger::log("Node ", node_index_, ": Failed to create decoder for ", msg.total_shards, " validators");
            stats_.messages_recovered_err++;
            msg.recovered = true;
            return false;
        }
        
        auto encoder = ec_cpp::resultGetValue(std::move(create_result));
        
        // Try to decode
        auto result = encoder.reconstruct(msg.shards);
        
        if (ec_cpp::resultHasError(result)) {
            Logger::log("Node ", node_index_, ": Recovery failed - decoding error");
            stats_.messages_recovered_err++;
            msg.recovered = true;
            return false;
        }
        
        // Get recovered data
        auto recovered_data = ec_cpp::resultGetValue(std::move(result));
        
        // Trim to original_size (ec-cpp may add padding)
        if (recovered_data.size() > msg.original_size) {
            recovered_data.resize(msg.original_size);
        }
        
        // Verify data
        bool valid = verify_test_data(recovered_data);
        
        if (valid) {
            Logger::log("Node ", node_index_, ": Recovery successful for slot ", key.slot, 
                       " from node ", key.source_node, " (", recovered_data.size(), " bytes)");
            stats_.messages_recovered_ok++;
        } else {
            Logger::log("Node ", node_index_, ": Recovery failed - data verification error");
            stats_.messages_recovered_err++;
        }
        
        msg.recovered = true;
        
        return valid;
    }
    
    // Verify that data matches test pattern (increment)
    bool verify_test_data(const std::vector<uint8_t>& data) const {
        if (data.size() != data_size_) {
            Logger::log("Node ", node_index_, ": Data size mismatch: ", 
                       data.size(), " vs expected ", data_size_);
            return false;
        }
        
        const uint32_t* data_ptr = reinterpret_cast<const uint32_t*>(data.data());
        size_t word_count = data_size_ / sizeof(uint32_t);
        
        for (size_t i = 0; i < word_count; ++i) {
            if (data_ptr[i] != static_cast<uint32_t>(i)) {
                Logger::log("Node ", node_index_, ": Data mismatch at word ", i, 
                           ": ", data_ptr[i], " vs expected ", i);
                return false;
            }
        }
        
        return true;
    }
    
    size_t node_index_;
    size_t n_validators_;
    size_t data_size_;
    mutable std::mutex mutex_;
    VerifierStats stats_;
    std::map<MessageKey, PendingMessage> pending_messages_;
    std::set<MessageKey> recovered_messages_;  // Track successfully recovered messages to prevent re-adding
};
