#pragma once

#include <coroutine>
#include <memory>

struct Task {
    struct promise_type {
        std::suspend_always initial_suspend() { return {}; }
        std::suspend_never final_suspend() noexcept { return {}; }
        void unhandled_exception() {}
        void return_void() {}
        Task get_return_object() {
            return Task{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
    };
    
    Task(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
    
    ~Task() {
        // Корутина с final_suspend() = suspend_never автоматически уничтожается при завершении
        // Не нужно явно уничтожать завершенную корутину
        // Просто обнуляем handle
        handle_ = {};
    }
    
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    
    Task(Task&& other) noexcept : handle_(other.handle_) {
        other.handle_ = {};
    }
    
    Task& operator=(Task&& other) noexcept {
        if (this != &other) {
            handle_ = other.handle_;
            other.handle_ = {};
        }
        return *this;
    }
    
    void resume() {
        if (handle_ && !handle_.done()) {
            handle_.resume();
        }
    }
    
    bool done() const {
        return !handle_ || handle_.done();
    }
    
private:
    std::coroutine_handle<promise_type> handle_;
};

class IInstance {
public:
    virtual ~IInstance() = default;
    virtual Task run() = 0;
};

