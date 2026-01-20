#pragma once

#include <variant>
#include <string>

class Error {
public:
    Error(const std::string& message) : message_(message) {}
    const std::string& message() const { return message_; }
    
private:
    std::string message_;
};

template<typename T, typename E = Error>
class Result {
public:
    static Result Ok(T value) {
        return Result(std::move(value));
    }
    
    static Result Err(E error) {
        return Result(std::move(error));
    }
    
    bool is_ok() const {
        return std::holds_alternative<T>(data_);
    }
    
    bool is_err() const {
        return std::holds_alternative<E>(data_);
    }
    
    T& unwrap() {
        if (is_err()) {
            throw std::runtime_error("Attempted to unwrap error result");
        }
        return std::get<T>(data_);
    }
    
    const T& unwrap() const {
        if (is_err()) {
            throw std::runtime_error("Attempted to unwrap error result");
        }
        return std::get<T>(data_);
    }
    
    E& unwrap_err() {
        if (is_ok()) {
            throw std::runtime_error("Attempted to unwrap error from ok result");
        }
        return std::get<E>(data_);
    }
    
    const E& unwrap_err() const {
        if (is_ok()) {
            throw std::runtime_error("Attempted to unwrap error from ok result");
        }
        return std::get<E>(data_);
    }
    
private:
    Result(T value) : data_(std::move(value)) {}
    Result(E error) : data_(std::move(error)) {}
    
    std::variant<T, E> data_;
};

