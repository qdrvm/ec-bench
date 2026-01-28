#pragma once

#include "net_data.hpp"
#include <vector>
#include <cstdint>

// Интерфейс для Routing компонента
// Template parameter UseBitfields controls NetData type
template<bool UseBitfields>
class IRouting {
public:
    virtual ~IRouting() = default;
    
    // Разбивает данные на чанки с erasure-coding
    // data - исходные данные
    // slot - номер слота
    // source_node - индекс узла-источника
    // Возвращает список NetData структур с чанками
    virtual std::vector<NetData<UseBitfields>> encode_data(
        const std::vector<uint8_t>& data,
        uint64_t slot,
        uint32_t source_node
    ) = 0;
    
    // Получить количество data чанков для данных указанного размера
    virtual size_t get_data_chunk_count(size_t data_size) const = 0;
    
    // Получить общее количество чанков (data + parity)
    virtual size_t get_total_chunk_count(size_t data_size) const = 0;
};

