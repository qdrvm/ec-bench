#pragma once

#include "irouting.hpp"
#include "config.hpp"
#include "logger.hpp"
#include <ec-cpp/ec-cpp.hpp>

class Routing : public IRouting {
public:
    Routing(size_t n_validators = 0, size_t chunk_size = Config::kChunkSize, size_t recovery_ratio = Config::kRecoveryRatio)
        : n_validators_(n_validators)
        , chunk_size_(chunk_size)
        , recovery_ratio_(recovery_ratio) {
    }
    
    std::vector<NetData> encode_data(
        const std::vector<uint8_t>& data,
        uint64_t slot,
        uint32_t source_node
    ) override {
        if (data.empty()) {
            return {};
        }
        
        if (n_validators_ == 0) {
            Logger::log("Routing: n_validators not set");
            return {};
        }
        
        Logger::log("Routing: encoding ", data.size(), " bytes for ", n_validators_, " validators");
        
        // Create encoder for n_validators
        auto create_result = ec_cpp::create(n_validators_);
        if (ec_cpp::resultHasError(create_result)) {
            Logger::log("Routing: failed to create encoder");
            return {};
        }
        
        auto encoder = ec_cpp::resultGetValue(std::move(create_result));
        
        // Encode data
        auto encode_result = encoder.encode(ec_cpp::Slice<uint8_t>{
            const_cast<uint8_t*>(data.data()), 
            data.size()
        });
        
        if (ec_cpp::resultHasError(encode_result)) {
            Logger::log("Routing: encoding failed");
            return {};
        }
        
        auto shards = ec_cpp::resultGetValue(std::move(encode_result));
        
        Logger::log("Routing: created ", shards.size(), " shards");
        
        // Get recovery threshold
        auto threshold_result = ec_cpp::getRecoveryThreshold(n_validators_);
        uint32_t recovery_threshold = 0;
        if (!ec_cpp::resultHasError(threshold_result)) {
            recovery_threshold = static_cast<uint32_t>(
                ec_cpp::resultGetValue(std::move(threshold_result))
            );
        }
        
        // Create NetData structures for each shard
        std::vector<NetData> result;
        result.reserve(shards.size());
        
        for (size_t i = 0; i < shards.size(); ++i) {
            NetData net_data;
            net_data.slot = slot;
            net_data.source_node = source_node;
            net_data.shard_index = static_cast<uint32_t>(i);
            net_data.total_shards = static_cast<uint32_t>(shards.size());
            net_data.recovery_threshold = recovery_threshold;
            net_data.original_size = static_cast<uint32_t>(data.size());
            net_data.shard_data = std::move(shards[i]);
            
            result.push_back(std::move(net_data));
        }
        
        return result;
    }
    
    size_t get_data_chunk_count(size_t data_size) const override {
        // For ec-cpp the number of "chunks" is the number of validators
        // But this method is used for calculations, so keep old logic
        return Config::calculate_data_chunks(data_size);
    }
    
    size_t get_total_chunk_count(size_t data_size) const override {
        size_t data_chunks = get_data_chunk_count(data_size);
        return Config::calculate_total_chunks(data_chunks);
    }
    
private:
    size_t n_validators_;
    size_t chunk_size_;
    size_t recovery_ratio_;
};
