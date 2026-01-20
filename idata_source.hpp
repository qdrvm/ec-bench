#pragma once

#include <coroutine>
#include <optional>
#include <vector>
#include <cstdint>

// Результат генерации данных
struct GeneratedData {
    uint64_t slot;                   // Номер слота
    std::vector<uint8_t> data;       // Сгенерированные данные
};

// Awaitable для генератора данных
class IDataSource {
public:
    virtual ~IDataSource() = default;
    
    // Асинхронный генератор данных
    struct DataTask {
        struct promise_type {
            std::optional<GeneratedData> value_;
            std::exception_ptr exception_;
            std::coroutine_handle<> awaiting_coro_ = nullptr;
            
            DataTask get_return_object() {
                return DataTask{std::coroutine_handle<promise_type>::from_promise(*this)};
            }
            
            std::suspend_never initial_suspend() { return {}; }
            
            auto final_suspend() noexcept {
                struct FinalAwaiter {
                    std::coroutine_handle<> awaiting_coro_;
                    
                    bool await_ready() const noexcept { return false; }
                    void await_suspend(std::coroutine_handle<>) noexcept {
                        if (awaiting_coro_) {
                            awaiting_coro_.resume();
                        }
                    }
                    void await_resume() noexcept {}
                };
                return FinalAwaiter{awaiting_coro_};
            }
            
            void unhandled_exception() {
                exception_ = std::current_exception();
            }
            
            void return_value(std::optional<GeneratedData> value) {
                value_ = std::move(value);
            }
        };
        
        std::coroutine_handle<promise_type> handle_;
        
        DataTask(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
        
        ~DataTask() {
            if (handle_ && !handle_.done()) {
                handle_.destroy();
            }
        }
        
        DataTask(const DataTask&) = delete;
        DataTask& operator=(const DataTask&) = delete;
        
        DataTask(DataTask&& other) noexcept : handle_(other.handle_) {
            other.handle_ = {};
        }
        
        DataTask& operator=(DataTask&& other) noexcept {
            if (this != &other) {
                if (handle_ && !handle_.done()) {
                    handle_.destroy();
                }
                handle_ = other.handle_;
                other.handle_ = {};
            }
            return *this;
        }
        
        struct DataAwaiter {
            std::coroutine_handle<promise_type> handle_;
            
            bool await_ready() const noexcept {
                return handle_.done();
            }
            
            void await_suspend(std::coroutine_handle<> awaiting_coro) {
                handle_.promise().awaiting_coro_ = awaiting_coro;
                if (handle_.done()) {
                    awaiting_coro.resume();
                }
            }
            
            std::optional<GeneratedData> await_resume() {
                if (handle_.promise().exception_) {
                    std::rethrow_exception(handle_.promise().exception_);
                }
                return std::move(handle_.promise().value_);
            }
        };
        
        auto operator co_await() {
            return DataAwaiter{handle_};
        }
    };
    
    // Ждет начала следующего слота и генерирует данные если этот узел должен генерировать
    virtual DataTask wait_for_data() = 0;
    
    // Получить текущий слот
    virtual uint64_t get_current_slot() const = 0;
};

