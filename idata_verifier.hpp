#pragma once

#include "net_data.hpp"
#include <cstdint>

// Статистика верификатора
struct VerifierStats {
    uint64_t chunks_received = 0;          // Всего принято чанков
    uint64_t messages_recovered_ok = 0;    // Успешно восстановленных сообщений
    uint64_t messages_recovered_err = 0;   // Восстановленных с ошибкой
    uint64_t messages_pending = 0;         // Ожидающих восстановления (не хватает чанков)
};

// Интерфейс для DataVerifier компонента
// Template parameter UseBitfields controls NetData type
template<bool UseBitfields>
class IDataVerifier {
public:
    virtual ~IDataVerifier() = default;
    
    // Добавить полученный чанк
    // Возвращает true если после добавления этого чанка сообщение было восстановлено
    virtual bool add_chunk(const NetData<UseBitfields>& chunk) = 0;
    
    // Получить текущую статистику
    virtual VerifierStats get_stats() const = 0;
    
    // Сбросить статистику
    virtual void reset_stats() = 0;
    
    // Вывести статистику в лог
    virtual void log_stats() const = 0;
};

