#pragma once

#include "irouting.hpp"
#include "config.hpp"
#include "logger.hpp"
#include <ec-cpp/ec-cpp.hpp>
#include <algorithm>
#include <cmath>

namespace {
    // Вспомогательные функции для вычисления размера шарда
    // Основаны на логике из ec-cpp/reed-solomon.hpp
    
    // Вычисляет ближайшую меньшую степень двойки
    // Основано на math::nextLowPowerOf2 из ec-cpp
    inline size_t nextLowPowerOf2(size_t k) {
        if (k <= 1) return 1;
        // Используем встроенную функцию для подсчета ведущих нулей
        // Это эквивалентно log2(k >> 1)
        size_t p = (k <= 1) ? 0 : (64 - __builtin_clzll(k >> 1));
        return (1ULL << p);
    }
    
    // Вычисляет recovery threshold (k) для заданного количества валидаторов
    inline size_t getRecoveryThreshold(size_t n_validators) {
        if (n_validators <= 1) return 1;
        return ((n_validators - 1) / 3) + 1;
    }
    
    // Вычисляет размер шарда для заданных параметров
    // Основано на функции shardLen из reed-solomon.hpp
    inline size_t calculateShardSize(size_t data_size, size_t n_validators) {
        // k = recovery threshold
        size_t k = getRecoveryThreshold(n_validators);
        // k_po2 = ближайшая меньшая степень двойки от k
        size_t k_po2 = nextLowPowerOf2(k);
        
        // payload_symbols = количество символов (каждый символ = 2 байта)
        size_t payload_symbols = (data_size + 1) / 2;
        // shard_symbols_ceil = округление вверх
        size_t shard_symbols_ceil = (payload_symbols + k_po2 - 1) / k_po2;
        // shard_bytes = размер шарда в байтах
        size_t shard_bytes = shard_symbols_ceil * 2;
        
        return shard_bytes;
    }
    
    // Вычисляет размер NetData при сериализации для заданных параметров
    // Формат: [type:1][slot:8][source_node:4][shard_index:4][total_shards:4][shard_size:4]
    //         [shard_data:variable][bitfield_size:4][bitfield_data:variable]
    // bitfield_data = [num_bits:8][data:(total_shards+7)/8]
    inline size_t calculateNetDataSize(size_t shard_data_size, size_t total_shards) {
        // Message type
        size_t size = 1;
        // Header: slot(8) + source_node(4) + shard_index(4) + total_shards(4) + shard_size(4)
        size += 8 + 4 + 4 + 4 + 4;
        // Shard data
        size += shard_data_size;
        // Bitfield size field
        size += 4;
        // Bitfield: num_bits(8) + data((total_shards+7)/8)
        size += 8 + (total_shards + 7) / 8;
        
        return size;
    }
    
    // Находит оптимальное количество валидаторов для заданного размера чанка с учетом MTU
    // Возвращает количество валидаторов, при котором размер NetData не превышает MTU
    // и размер шарда максимально близок к target_chunk_size
    inline size_t findOptimalValidators(size_t data_size, size_t target_chunk_size, size_t min_validators = 2, size_t max_validators = 65536) {
        size_t best_validators = min_validators;
        size_t best_diff = SIZE_MAX;
        bool found_valid = false;
        
        // Ограничиваем максимальное количество валидаторов разумным значением
        size_t effective_max = std::min(max_validators, static_cast<size_t>(65536));
        
        // Перебираем возможные количества валидаторов
        for (size_t n = min_validators; n <= effective_max; n++) {
            size_t shard_size = calculateShardSize(data_size, n);
            
            // Проверяем, что NetData поместится в MTU
            size_t netdata_size = calculateNetDataSize(shard_size, n);
            if (netdata_size > Config::kMaxUdpPayload) {
                // Этот вариант не подходит, пропускаем
                continue;
            }
            
            found_valid = true;
            
            // Вычисляем разницу от целевого размера
            size_t diff = (shard_size > target_chunk_size) ? (shard_size - target_chunk_size) : (target_chunk_size - shard_size);
            
            if (diff < best_diff) {
                best_diff = diff;
                best_validators = n;
            }
            
            // Если нашли точное совпадение, можно остановиться
            if (diff == 0) {
                break;
            }
        }
        
        // Если не нашли ни одного варианта, который помещается в MTU,
        // возвращаем вариант с минимальным размером NetData
        if (!found_valid) {
            size_t min_netdata_size = SIZE_MAX;
            for (size_t n = min_validators; n <= effective_max; n++) {
                size_t shard_size = calculateShardSize(data_size, n);
                size_t netdata_size = calculateNetDataSize(shard_size, n);
                if (netdata_size < min_netdata_size) {
                    min_netdata_size = netdata_size;
                    best_validators = n;
                }
            }
        }
        
        return best_validators;
    }
}

template<bool UseBitfields>
class Routing : public IRouting<UseBitfields> {
public:
    Routing(size_t n_validators = 0, size_t chunk_size = Config::kChunkSize, size_t recovery_ratio = Config::kRecoveryRatio)
        : n_validators_(n_validators)
        , chunk_size_(chunk_size)
        , recovery_ratio_(recovery_ratio) {
    }
    
    std::vector<NetData<UseBitfields>> encode_data(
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
        
        // Вычисляем оптимальное количество валидаторов с учетом MTU
        // Используем chunk_size_ как целевой размер шарда, но проверяем, что NetData поместится в MTU
        size_t optimal_validators = findOptimalValidators(data.size(), chunk_size_, 2, 65536);
        
        // Используем оптимальное количество валидаторов для кодирования
        size_t validators_to_use = optimal_validators;
        
        // Вычисляем ожидаемый размер шарда и NetData для отладки
        size_t expected_shard_size = calculateShardSize(data.size(), validators_to_use);
        size_t expected_netdata_size = calculateNetDataSize(expected_shard_size, validators_to_use);
        
        Logger::log("Routing: encoding ", data.size(), " bytes for ", n_validators_, " nodes");
        Logger::log("Routing: using ", validators_to_use, " validators for optimal shard size (target: ", chunk_size_, 
                   " bytes, expected shard: ", expected_shard_size, " bytes, NetData size: ", expected_netdata_size, 
                   " bytes, MTU limit: ", Config::kMaxUdpPayload, " bytes)");
        
        // Проверяем, что NetData поместится в MTU
        if (expected_netdata_size > Config::kMaxUdpPayload) {
            Logger::log("Routing: WARNING - NetData size (", expected_netdata_size, 
                       " bytes) exceeds MTU limit (", Config::kMaxUdpPayload, " bytes)");
            Logger::log("Routing: This may cause packet fragmentation. Consider reducing data size or increasing MTU.");
        }
        
        // Create encoder with optimal validators count
        auto create_result = ec_cpp::create(validators_to_use);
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
        
        Logger::log("Routing: created ", shards.size(), " shards (shard size: ", 
                   (shards.empty() ? 0 : shards[0].size()), " bytes)");
        
        // Распределяем шарды между узлами по round-robin
        // Если шардов больше узлов, каждый узел может получить несколько шардов
        // Если шардов меньше узлов, шарды распределяются циклически
        
        // Важно: total_shards должен быть равен фактическому количеству валидаторов,
        // использованному при кодировании, а не количеству узлов
        // Это нужно для правильного восстановления данных
        uint32_t actual_total_shards = static_cast<uint32_t>(validators_to_use);
        
        // Создаем NetData структуры для всех шардов
        // Каждый шард отправляется узлу по round-robin: шард i отправляется узлу (i % n_validators_)
        std::vector<NetData<UseBitfields>> result;
        result.reserve(shards.size());
        
        for (size_t shard_idx = 0; shard_idx < shards.size(); ++shard_idx) {
            NetData<UseBitfields> net_data;
            net_data.slot = slot;
            net_data.source_node = source_node;
            net_data.shard_index = static_cast<uint32_t>(shard_idx);  // Индекс шарда в исходном массиве
            net_data.total_shards = actual_total_shards;  // Фактическое количество валидаторов
            net_data.shard_data = shards[shard_idx];  // Данные шарда
            if constexpr (UseBitfields) {
                // Initialize empty bitfield
                net_data.available_chunks = Bitfield(actual_total_shards);
            }
            
            result.push_back(std::move(net_data));
        }
        
        Logger::log("Routing: distributed ", result.size(), " shards to ", n_validators_, " nodes (round-robin)");
        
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
