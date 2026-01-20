#pragma once

#include <coroutine>
#include <vector>
#include <cstdint>
#include <optional>

// Результат чтения из сети - включает индекс отправителя
struct NetworkReadResult {
    std::vector<uint8_t> data;
    std::optional<size_t> sender_index; // Индекс узла-отправителя (если известен)
};

// Абстрактный класс для сетевого интерфейса
class INetwork {
public:
    virtual ~INetwork() = default;
    
    // Асинхронный метод чтения данных на корутинах
    struct ReadTask {
        struct final_awaiter {
            std::coroutine_handle<> awaiting_coro_;
            
            bool await_ready() const noexcept {
                return false;
            }
            
            void await_suspend(std::coroutine_handle<> /*h*/) noexcept {
                // Это не должно вызываться, так как мы всегда suspend
            }
            
            void await_resume() noexcept {}
        };
        
        struct promise_type {
            NetworkReadResult value_;
            std::exception_ptr exception_;
            std::coroutine_handle<> awaiting_coro_ = nullptr;
            
            ReadTask get_return_object() {
                return ReadTask{std::coroutine_handle<promise_type>::from_promise(*this)};
            }
            
            std::suspend_never initial_suspend() { return {}; }
            
            final_awaiter final_suspend() noexcept {
                // Возобновляем ожидающую корутину, если она есть
                if (awaiting_coro_) {
                    awaiting_coro_.resume();
                }
                return final_awaiter{};
            }
            
            void unhandled_exception() {
                exception_ = std::current_exception();
            }
            
            void return_value(NetworkReadResult value) {
                value_ = std::move(value);
            }
        };
        
        ReadTask(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
        
        ~ReadTask() {
            if (handle_ && !handle_.done()) {
                handle_.destroy();
            }
        }
        
        ReadTask(const ReadTask&) = delete;
        ReadTask& operator=(const ReadTask&) = delete;
        
        ReadTask(ReadTask&& other) noexcept : handle_(other.handle_) {
            other.handle_ = {};
        }
        
        ReadTask& operator=(ReadTask&& other) noexcept {
            if (this != &other) {
                if (handle_ && !handle_.done()) {
                    handle_.destroy();
                }
                handle_ = other.handle_;
                other.handle_ = {};
            }
            return *this;
        }
        
        struct ReadAwaiter {
            std::coroutine_handle<promise_type> handle_;
            
            bool await_ready() const noexcept {
                return handle_.done();
            }
            
            void await_suspend(std::coroutine_handle<> awaiting_coro) {
                // Сохраняем handle ожидающей корутины в promise
                handle_.promise().awaiting_coro_ = awaiting_coro;
                
                // Если корутина уже завершена, возобновляем ожидающую корутину сразу
                if (handle_.done()) {
                    awaiting_coro.resume();
                }
            }
            
            NetworkReadResult await_resume() {
                if (handle_.promise().exception_) {
                    std::rethrow_exception(handle_.promise().exception_);
                }
                return std::move(handle_.promise().value_);
            }
        };
        
        auto operator co_await() {
            return ReadAwaiter{handle_};
        }
        
    private:
        std::coroutine_handle<promise_type> handle_;
    };
    
    virtual ReadTask read() = 0;
    
    // Синхронный метод отправки данных на узел по индексу
    virtual bool write(size_t node_index, const std::vector<uint8_t>& data) = 0;
};
